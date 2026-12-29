/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "TreeTuner.h"
#include "ModulePruning.h"
#include "../BranchTuner.h"
#include "../PartitionSearch.h"
#include "../PreferredLevels.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../../core/ColumnarIds.h"
#include "../../core/IdVector.h"
#include "../../objective/MemCorrection.h"
#include "../../utils/Console.h"

#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  // Reads the links of a leaf node from the tree. The leaf nodes are numbered by their index.
  class LeafLinks {
  public:
    explicit LeafLinks(PartitionTree& tree) : m_tree(tree) {}

    template <typename Function>
    void operator()(int leaf, const Function& function)
    {
      InfoNode& node = *m_tree.leafNodes()[static_cast<std::size_t>(leaf)];
      for (const InfoEdge& edge : m_tree.outEdges(node, m_scratch))
        function(static_cast<int>(edge.neighbour->index), edge.flow);
      for (const InfoEdge& edge : m_tree.inEdges(node, m_scratch))
        function(static_cast<int>(edge.neighbour->index), edge.flow);
    }

  private:
    PartitionTree& m_tree;
    PartitionTree::EdgeScratch m_scratch;
  };

  using Tuner = BranchTuner<LeafLinks>;

  // The levels of the tree with all leaf nodes at the same depth. A leaf module that is higher up is
  // there once more on each level below it.
  class LevelsOfTree {
  public:
    explicit LevelsOfTree(PartitionTree& tree) : m_levels(static_cast<int>(tree.maxTreeDepth()))
    {
      const auto& leafNodes = tree.leafNodes();
      for (InfoNode& module : tree.root())
        addModule(module, static_cast<int>(m_levels.size()) - 1, -1);
      m_levels[0].units.reserve(leafNodes.size());
      m_levels[0].module.reserve(leafNodes.size());
      for (const InfoNode* node : leafNodes) {
        m_levels[0].units.emplace_back(node->data.exitFlow, node->data.enterFlow, node->data.flow);
        m_levels[0].module.push_back(static_cast<int>(node->parent()->index));
      }
      // Now that the leaf modules have been asked for theirs, for LeafLinks
      unsigned int leaf = 0;
      for (InfoNode* node : leafNodes)
        node->index = leaf++;
    }

    IdVector<Tuner::Level> take() { return std::move(m_levels); }
    // Of the modules with a single module in them, which have none in the tuner
    double codelengthLeftOut() const { return m_codelengthLeftOut; }

  private:
    // A leaf module gets the index that it has on level 1
    void addModule(InfoNode& node, int level, int above)
    {
      const bool isLeafModule = node.isLeafModule();
      for (;; --level) {
        const int index = static_cast<int>(m_levels[level].units.size());
        m_levels[level].units.emplace_back(node.data.exitFlow, node.data.enterFlow, node.data.enterFlow);
        if (above >= 0)
          m_levels[level].module.push_back(above);
        above = index;
        if (!isLeafModule || level == 1)
          break;
      }
      if (isLeafModule) {
        node.index = static_cast<unsigned int>(above);
        return;
      }
      if (node.childDegree() == 1)
        m_codelengthLeftOut += node.codelength;
      for (InfoNode& child : node)
        addModule(child, level - 1, above);
    }

    IdVector<Tuner::Level> m_levels;
    double m_codelengthLeftOut = 0.0;
  };

  // The path to each leaf node, with those in the same module after each other. Modules without
  // units, and modules of a single module, are left out.
  class PathsOfLevels {
  public:
    PathsOfLevels(const Tuner& tuner, const std::vector<InfoNode*>& leafNodes) : m_levels(tuner.levels()), m_leafNodes(leafNodes), m_unitsOf(tuner.levels().size())
    {
      for (int level = 1; level <= tuner.topLevel(); ++level)
        m_unitsOf[level] = Groups(tuner.levels()[level - 1].module, tuner.sizeOf(level));
      m_paths.reserve(leafNodes.size());
      for (int module = 0; module < tuner.sizeOf(tuner.topLevel()); ++module)
        addPathsWithin(tuner.topLevel(), module);
    }

    NodePaths take() { return std::move(m_paths); }

  private:
    void addPathsWithin(int level, int module)
    {
      const int numUnits = m_levels[level].units[module].numUnits; // Without those that are empty
      if (numUnits == 0)
        return;
      const bool isLeftOut = numUnits == 1 && level > 1;
      if (!isLeftOut)
        m_path.push_back(++m_numModules);
      unsigned int child = 0;
      for (const int unit : m_unitsOf[level][module]) {
        if (level > 1) {
          addPathsWithin(level - 1, unit);
          continue;
        }
        m_path.push_back(++child);
        m_paths.emplace_back(m_leafNodes[static_cast<std::size_t>(unit)]->stateId, m_path);
        m_path.pop_back();
      }
      if (!isLeftOut)
        m_path.pop_back();
    }

    const IdVector<Tuner::Level>& m_levels;
    const std::vector<InfoNode*>& m_leafNodes;
    IdVector<Groups> m_unitsOf; // On the level below, for each level
    Path m_path;
    unsigned int m_numModules = 0;
    NodePaths m_paths;
  };

  std::unique_ptr<MemCorrection> makePhysicalNodes(const std::vector<InfoNode*>& leafNodes)
  {
    IdVector<int> physicalNodes;
    IdVector<double> flow;
    physicalNodes.reserve(leafNodes.size());
    flow.reserve(leafNodes.size());
    for (const InfoNode* node : leafNodes) {
      physicalNodes.push_back(static_cast<int>(node->physicalId));
      flow.push_back(node->data.flow);
    }
    return std::make_unique<MemCorrection>(physicalNodes, std::move(flow));
  }

  // Returns how much shorter the codelength gets
  double tune(Tuner& tuner, const PartitionSearch& search)
  {
    double gain = 0.0;
    if (search.getConfig().haveMemory()) {
      const auto physicalNodes = makePhysicalNodes(search.tree().leafNodes());
      gain = tuner.tuneLeaves({ physicalNodes.get() });
    } else {
      gain = tuner.tuneLeaves({});
    }
    return gain + tuner.tuneModules();
  }

  bool canPriceMoves(const PartitionSearch& search)
  {
    const Config& config = search.getConfig();
    return search.tree().objective().isPlainMapEquation() && !config.recordsTeleportation() && !prefersNumberOfLevels(config) && !search.tree().haveHardPartition();
  }

} // namespace

void tuneTree(PartitionSearch& search)
{
  PartitionTree& tree = search.tree();
  constexpr unsigned int minDepth = 3;
  if (tree.maxTreeDepth() < minDepth || !canPriceMoves(search))
    return;

  SearchProgress progress("Tune tree");
  const double codelengthBefore = tree.getHierarchicalCodelength();
  double gain = 0.0;
  NodePaths tuned;
  {
    BranchTunerOptions options;
    options.minGainOfSweep = tree.getOneLevelCodelength() * search.getConfig().minimumRelativeTuneIterationImprovement;
    options.leavesOutSingles = true; // PathsOfLevels does
    options.randomIndex = [&](std::size_t size) { return search.random().randInt(0, static_cast<unsigned int>(size - 1)); };
    options.pollInterrupt = [&] { search.pollInterrupt(); };
    LevelsOfTree levels(tree);
    Tuner tuner(levels.take(), LeafLinks(tree), std::move(options));
    gain = levels.codelengthLeftOut() + tune(tuner, search);
    if (gain > search.getConfig().minimumCodelengthImprovement)
      tuned = PathsOfLevels(tuner, tree.leafNodes()).take();
  }
  if (!tuned.empty()) {
    Log::ScopedMute muteInitialPartition;
    search.initTree(tuned);
#if INFOMAP_CHECK_INVARIANTS
    checkCodelength(tree, codelengthBefore - gain, tree.getHierarchicalCodelength(), "tuning the tree");
#endif
    dissolveUnprofitableModules(tree);
    checkInvariants(tree, "tuning the tree");
  }
  progress.addStep(codelengthBefore, tree.getHierarchicalCodelength());
  progress.finish(FMT_STRING("codelength {}, {} top modules"), logText(tree.getHierarchicalCodelength()), tree.numTopModules());
}

} // namespace infomap
