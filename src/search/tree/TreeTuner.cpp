/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "TreeTuner.h"
#include "ModulePruning.h"
#include "../PartitionSearch.h"
#include "../PreferredLevels.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../../core/ColumnarIds.h"
#include "../../core/IdVector.h"
#include "../../objective/MemCorrection.h"
#include "../../objective/MoveCandidates.h"
#include "../../utils/Console.h"
#include "../../utils/infomath.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <numeric>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  constexpr int maxSweeps = 10;

  double atLeastZero(double flow) { return std::max(flow, 0.0); }

  // A leaf node or a module, as a unit that moves and as a module that has units
  struct Unit {
    double exit = 0.0;
    double enter = 0.0;
    double use = 0.0; // How often its codeword is used: the flow of a leaf node, else the enter flow
    double useOfUnits = 0.0; // The sum of that over the units in it
    double codelength = 0.0; // Its own part of the codelength of the tree
    int numUnits = 0;
  };

  struct Link {
    int unit;
    double flow; // In both directions, which is all that the codelength of a module depends on
  };

  // The units of one level, with the leaf nodes on level 0
  struct Level {
    IdVector<Unit> units;
    IdVector<int> module; // On the level above. Empty for the top modules.
    // The links of unit u are links[firstLink[u]] up to links[firstLink[u + 1]]. The leaf nodes have
    // theirs in the tree.
    IdVector<std::size_t> firstLink;
    IdVector<Link> links;
  };

  /**
   * The tree with all leaf nodes at the same depth. A leaf module that is higher up is there once
   * more on each level below it. A module with a single module in it has no codelength, as it is
   * left out when the levels are made into a tree again.
   */
  class TreeTuner {
  public:
    explicit TreeTuner(PartitionSearch& search) : m_search(search), m_tree(search.tree()), m_levels(static_cast<int>(m_tree.maxTreeDepth()))
    {
      addUnits();
      for (int level = 1; level <= topLevel(); ++level) {
        for (Unit& module : m_levels[level].units)
          module.codelength = codelengthOf(level, module);
      }
      for (const Unit& module : m_levels[topLevel()].units)
        m_useOfTopModules += module.enter;
      m_place.assign(largestLevel(), -1);
    }

    // Returns how much shorter the codelength gets
    double tune()
    {
      addPhysicalNodes();
      double gain = m_codelengthLeftOut + tuneLevel(0);
      m_physicalNodes.reset();
      for (int level = 1; level < topLevel(); ++level) {
        addLinks(level);
        gain += tuneLevel(level);
        m_levels[level - 1].links = {};
      }
      return gain;
    }

    // The path to each leaf node, with those in the same module after each other
    NodePaths paths() const
    {
      NodePaths paths;
      paths.reserve(m_tree.leafNodes().size());
      IdVector<Groups> unitsOf(m_levels.size());
      for (int level = 1; level <= topLevel(); ++level)
        unitsOf[level] = Groups(m_levels[level - 1].module, sizeOf(level));
      Path path;
      for (int module = 0; module < sizeOf(topLevel()); ++module)
        addPathsWithin(unitsOf, topLevel(), module, path, paths);
      return paths;
    }

  private:
    // A module that has links to the unit that is visited, or has such a module in it
    struct LinkedModule {
      int module;
      int above; // The place of the module above it, among those on that level
      double flow; // On the links between the unit and the module
    };

    int topLevel() const { return static_cast<int>(m_levels.size()) - 1; }
    int sizeOf(int level) const { return static_cast<int>(m_levels[level].units.size()); }

    int largestLevel() const
    {
      int size = 0;
      for (int level = 1; level <= topLevel(); ++level)
        size = std::max(size, sizeOf(level));
      return size;
    }

    static double codelengthOf(int level, double exit, double enter, double useOfUnits, int numUnits)
    {
      if (numUnits == 0 || (numUnits == 1 && level > 1))
        return 0.0;
      // The use of the codebook, less the codeword to exit it. The enter flow is what the codeword
      // for the module takes off the codelength of the codebook above.
      return infomath::plogp(exit + useOfUnits) - infomath::plogp(exit) - infomath::plogp(enter);
    }
    static double codelengthOf(int level, const Unit& module) { return codelengthOf(level, module.exit, module.enter, module.useOfUnits, module.numUnits); }

    // ===================================================
    // Start
    // ===================================================

    void addUnits()
    {
      const auto& leafNodes = m_tree.leafNodes();
      m_levels[0].units.reserve(leafNodes.size());
      for (InfoNode& module : m_tree.root())
        addModule(module, topLevel(), -1);
      m_levels[0].module.resize(leafNodes.size());
      int leaf = 0;
      for (InfoNode* node : leafNodes) {
        const int module = static_cast<int>(node->parent()->index);
        m_levels[0].units.push_back({ node->data.exitFlow, node->data.enterFlow, node->data.flow });
        m_levels[0].module[leaf] = module;
        addTo(m_levels[1].units[module], node->data.flow);
        ++leaf;
      }
      // Their edges lead to other nodes, which are looked up by index from here on
      leaf = 0;
      for (InfoNode* node : leafNodes)
        node->index = static_cast<unsigned int>(leaf++);
    }

    // A leaf module gets the index that it has on level 1
    void addModule(InfoNode& node, int level, int above)
    {
      const bool isLeafModule = node.isLeafModule();
      for (;; --level) {
        Level& units = m_levels[level];
        const int index = sizeOf(level);
        units.units.push_back({ node.data.exitFlow, node.data.enterFlow, node.data.enterFlow });
        if (above >= 0) {
          units.module.push_back(above);
          addTo(m_levels[level + 1].units[above], node.data.enterFlow);
        }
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

    static void addTo(Unit& module, double use)
    {
      module.useOfUnits += use;
      ++module.numUnits;
    }

    void addPhysicalNodes()
    {
      if (!m_search.getConfig().haveMemory())
        return;
      IdVector<int> physicalNodes;
      IdVector<double> flow;
      physicalNodes.reserve(m_tree.leafNodes().size());
      flow.reserve(m_tree.leafNodes().size());
      for (const InfoNode* node : m_tree.leafNodes()) {
        physicalNodes.push_back(static_cast<int>(node->physicalId));
        flow.push_back(node->data.flow);
      }
      m_physicalNodes = std::make_unique<MemCorrection>(physicalNodes, std::move(flow));
      m_physicalNodes->initMoveLoop(m_levels[0].module, sizeOf(1));
      m_candidates.fit(sizeOf(1));
    }

    // Add up the links of the units below
    void addLinks(int level)
    {
      const Level& below = m_levels[level - 1];
      Level& units = m_levels[level];
      const Groups unitsOf(below.module, sizeOf(level));
      units.firstLink.assign(1, 0);
      units.firstLink.reserve(units.units.size() + 1);
      for (int unit = 0; unit < sizeOf(level); ++unit) {
        const std::size_t first = units.links.size();
        for (const int part : unitsOf[unit]) {
          forEachLink(level - 1, part, [&](int other, double flow) {
            const int target = below.module[other];
            if (target == unit)
              return;
            int& place = m_place[target];
            if (place < 0) {
              place = static_cast<int>(units.links.size() - first);
              units.links.push_back({ target, flow });
            } else {
              units.links[first + static_cast<std::size_t>(place)].flow += flow;
            }
          });
        }
        for (std::size_t i = first; i < units.links.size(); ++i)
          m_place[units.links[i].unit] = -1;
        units.firstLink.push_back(units.links.size());
      }
    }

    // Calls function(unit, flow)
    template <typename Function>
    void forEachLink(int level, int unit, Function function)
    {
      if (level == 0) {
        InfoNode& node = *m_tree.leafNodes()[static_cast<std::size_t>(unit)];
        for (const InfoEdge& edge : m_tree.outEdges(node, m_edgeScratch))
          function(static_cast<int>(edge.neighbour->index), edge.flow);
        for (const InfoEdge& edge : m_tree.inEdges(node, m_edgeScratch))
          function(static_cast<int>(edge.neighbour->index), edge.flow);
        return;
      }
      for (const Link& link : rowOf(m_levels[level].links, m_levels[level].firstLink, unit))
        function(link.unit, link.flow);
    }

    // ===================================================
    // Moves
    // ===================================================

    double tuneLevel(int level)
    {
      const double minGain = m_tree.getOneLevelCodelength() * m_search.getConfig().minimumRelativeTuneIterationImprovement;
      m_linked.resize(static_cast<std::size_t>(topLevel() - level));
      m_isEmptied.resize(m_linked.size());
      m_leaving.resize(m_linked.size() + 1);
      m_toVisit.assign(sizeOf(level), 1);
      IdVector<int> order(sizeOf(level));
      std::iota(order.begin(), order.end(), 0);
      double gain = 0.0;
      for (int sweep = 0; sweep < maxSweeps && !order.empty(); ++sweep) {
        m_search.pollInterrupt();
        shuffleBlocks(order);
        double gainOfSweep = 0.0;
        for (const int unit : order) {
          if (m_toVisit[unit] != 0)
            gainOfSweep += visit(level, unit);
        }
        gain += gainOfSweep;
        if (gainOfSweep < minGain)
          break;
        order.clear();
        for (int unit = 0; unit < sizeOf(level); ++unit) {
          if (m_toVisit[unit] != 0)
            order.push_back(unit);
        }
      }
      return gain;
    }

    // Nodes next to each other are often linked, and in memory together. A shuffle of whole blocks
    // keeps most of that.
    void shuffleBlocks(IdVector<int>& order)
    {
      constexpr std::size_t numInBlock = 256;
      const std::size_t blockSize = order.size() < 16 * numInBlock ? 1 : numInBlock;
      const auto begin = [&](std::size_t block) { return order.begin() + static_cast<std::ptrdiff_t>(block * blockSize); };
      for (std::size_t i = order.size() / blockSize; i > 1; --i) {
        const std::size_t j = m_search.random().randInt(0, static_cast<unsigned int>(i - 1));
        if (j != i - 1)
          std::swap_ranges(begin(i - 1), begin(i), begin(j));
      }
    }

    // Move the unit to the best module, if that shortens the codelength. Returns by how much.
    double visit(int level, int unit)
    {
      // Below this, the gain can be rounding, and units could move back and forth
      constexpr double minGain = 1e-12;
      m_toVisit[unit] = 0;
      findLinkedModules(level, unit);
      if (m_linked[0].size() == 1)
        return 0.0;
      if (m_physicalNodes != nullptr)
        pricePhysicalNodes(unit);
      const Unit& moved = m_levels[level].units[unit];
      priceLeaving(level, moved);

      double best = -minGain;
      std::size_t target = 0;
      for (std::size_t candidate = 1; candidate < m_linked[0].size(); ++candidate) {
        const double delta = priceMove(level, moved, candidate);
        if (delta < best) {
          best = delta;
          target = candidate;
        }
      }
      if (target == 0)
        return 0.0;

      const int from = m_levels[level].module[unit];
      const int to = m_linked[0][target].module;
      if (m_physicalNodes != nullptr)
        m_physicalNodes->applyMove(unit, from, to);
      m_levels[level].module[unit] = to;
      applyMove(level, moved, target);
      forEachLink(level, unit, [&](int other, double /*flow*/) { m_toVisit[other] = 1; });
      return -best;
    }

    // List the modules that the unit has links to, and those above them, up to the level where they
    // are all in the same one. The first on each level is the one that the unit is in.
    void findLinkedModules(int level, int unit)
    {
      const IdVector<int>& module = m_levels[level].module;
      std::vector<LinkedModule>* linked = m_linked.data();
      linked->clear();
      addFlowTo(*linked, module[unit], 0.0);
      forEachLink(level, unit, [&](int other, double flow) { addFlowTo(*linked, module[other], flow); });
      forgetPlaces(*linked);

      m_height = 1;
      while (linked->size() > 1 && level + m_height < topLevel()) {
        std::vector<LinkedModule>& above = m_linked[static_cast<std::size_t>(m_height)];
        above.clear();
        for (LinkedModule& below : *linked)
          below.above = addFlowTo(above, m_levels[level + m_height].module[below.module], below.flow);
        forgetPlaces(above);
        linked = &above;
        ++m_height;
      }
    }

    // Returns the place in the list
    int addFlowTo(std::vector<LinkedModule>& linked, int module, double flow)
    {
      int& place = m_place[module];
      if (place < 0) {
        place = static_cast<int>(linked.size());
        linked.push_back({ module, 0, flow });
      } else {
        linked[static_cast<std::size_t>(place)].flow += flow;
      }
      return place;
    }

    void forgetPlaces(const std::vector<LinkedModule>& linked)
    {
      for (const LinkedModule& each : linked)
        m_place[each.module] = -1;
    }

    // What each candidate changes for the codewords of the physical node
    void pricePhysicalNodes(int leaf)
    {
      m_candidates.start(0);
      m_candidates.finishLinked();
      for (const LinkedModule& candidate : m_linked[0])
        m_candidates.add(candidate.module);
      m_physicalDeltas.resize(m_linked[0].size());
      ColumnarCorrection::VisitCache visit;
      m_physicalNodes->moveDeltas(leaf, m_levels[0].module[leaf], m_candidates, m_levels[0].module, visit, m_physicalDeltas.data());
    }

    // The change of the codelength of the modules that the unit is in, from the lowest up to each
    // level, if it leaves them all
    void priceLeaving(int level, const Unit& moved)
    {
      m_leaving[0] = 0.0;
      double less = moved.use;
      bool isEmptied = true;
      for (int i = 0; i < m_height; ++i) {
        const LinkedModule& own = m_linked[i][0];
        const Unit& module = m_levels[level + 1 + i].units[own.module];
        const int numUnits = module.numUnits - (isEmptied ? 1 : 0);
        const double after = codelengthOf(level + 1 + i, atLeastZero(module.exit - moved.exit + own.flow), atLeastZero(module.enter - moved.enter + own.flow), atLeastZero(module.useOfUnits - less), numUnits);
        isEmptied = numUnits == 0;
        m_isEmptied[i] = isEmptied ? 1 : 0;
        m_leaving[i + 1] = m_leaving[i] + after - module.codelength;
        less = moved.enter - own.flow;
      }
    }

    double priceMove(int level, const Unit& moved, std::size_t candidate) const
    {
      double delta = m_physicalNodes != nullptr ? m_physicalDeltas[candidate] : 0.0;
      double more = moved.use;
      std::size_t place = candidate;
      int i = 0;
      for (; i < m_height && (i == 0 || place != 0); ++i) {
        const LinkedModule& joined = m_linked[i][place];
        const Unit& module = m_levels[level + 1 + i].units[joined.module];
        delta += codelengthOf(level + 1 + i, atLeastZero(module.exit + moved.exit - joined.flow), atLeastZero(module.enter + moved.enter - joined.flow), module.useOfUnits + more, module.numUnits + (i == 0 ? 1 : 0)) - module.codelength;
        more = moved.enter - joined.flow;
        place = static_cast<std::size_t>(joined.above);
      }
      delta += m_leaving[i];

      // The codebook that has both the module that the unit leaves and the one that it joins, which
      // can be that of the root
      const double less = moved.enter - m_linked[i - 1][0].flow;
      if (i == m_height)
        return delta + infomath::plogp(m_useOfTopModules + more - less) - infomath::plogp(m_useOfTopModules);
      const Unit& shared = m_levels[level + 1 + i].units[m_linked[i][0].module];
      return delta + codelengthOf(level + 1 + i, shared.exit, shared.enter, atLeastZero(shared.useOfUnits + more - less), shared.numUnits - m_isEmptied[i - 1]) - shared.codelength;
    }

    // Change the modules as priceMove() has priced it
    void applyMove(int level, const Unit& moved, std::size_t target)
    {
      double less = moved.use;
      double more = moved.use;
      bool isEmptied = true;
      std::size_t place = target;
      int i = 0;
      for (; i < m_height && (i == 0 || place != 0); ++i) {
        IdVector<Unit>& modules = m_levels[level + 1 + i].units;
        const LinkedModule& left = m_linked[i][0];
        Unit& from = modules[left.module];
        from.numUnits -= isEmptied ? 1 : 0;
        isEmptied = from.numUnits == 0;
        setFlow(from, level + 1 + i, from.exit - moved.exit + left.flow, from.enter - moved.enter + left.flow, from.useOfUnits - less);
        less = moved.enter - left.flow;

        const LinkedModule& joined = m_linked[i][place];
        Unit& to = modules[joined.module];
        to.numUnits += i == 0 ? 1 : 0;
        setFlow(to, level + 1 + i, to.exit + moved.exit - joined.flow, to.enter + moved.enter - joined.flow, to.useOfUnits + more);
        more = moved.enter - joined.flow;
        place = static_cast<std::size_t>(joined.above);
      }
      if (i == m_height) {
        m_useOfTopModules += more - less;
        return;
      }
      Unit& shared = m_levels[level + 1 + i].units[m_linked[i][0].module];
      shared.numUnits -= isEmptied ? 1 : 0;
      setFlow(shared, level + 1 + i, shared.exit, shared.enter, shared.useOfUnits + more - less);
    }

    static void setFlow(Unit& module, int level, double exit, double enter, double useOfUnits)
    {
      module.exit = atLeastZero(exit);
      module.enter = atLeastZero(enter);
      module.use = module.enter;
      module.useOfUnits = atLeastZero(useOfUnits);
      module.codelength = codelengthOf(level, module);
    }

    // ===================================================
    // Result
    // ===================================================

    void addPathsWithin(const IdVector<Groups>& unitsOf, int level, int module, Path& path, NodePaths& paths) const
    {
      const int numUnits = m_levels[level].units[module].numUnits;
      if (numUnits == 0)
        return;
      const bool isLeftOut = numUnits == 1 && level > 1;
      if (!isLeftOut)
        path.push_back(static_cast<unsigned int>(++m_numModulesInPaths));
      unsigned int child = 0;
      for (const int unit : unitsOf[level][module]) {
        if (level > 1) {
          addPathsWithin(unitsOf, level - 1, unit, path, paths);
          continue;
        }
        path.push_back(++child);
        paths.emplace_back(m_tree.leafNodes()[static_cast<std::size_t>(unit)]->stateId, path);
        path.pop_back();
      }
      if (!isLeftOut)
        path.pop_back();
    }

    PartitionSearch& m_search;
    PartitionTree& m_tree;
    IdVector<Level> m_levels; // The last one has the top modules
    double m_codelengthLeftOut = 0.0; // Of the modules with a single module in them
    double m_useOfTopModules = 0.0; // The sum of their enter flow

    // The physical nodes in each leaf module, while state nodes are moved
    std::unique_ptr<MemCorrection> m_physicalNodes;
    MoveCandidates m_candidates;
    IdVector<double> m_physicalDeltas;

    // For the unit that is visited
    IdVector<std::vector<LinkedModule>> m_linked; // On each level above it
    int m_height = 0; // The number of those levels that are in use
    IdVector<double> m_leaving;
    IdVector<char> m_isEmptied; // Whether the module that the unit is in has no other

    IdVector<char> m_toVisit;
    IdVector<int> m_place; // For each module its place in a list that is being made, or -1
    PartitionTree::EdgeScratch m_edgeScratch;
    mutable unsigned int m_numModulesInPaths = 0;
  };

} // namespace

bool canTuneTree(const PartitionSearch& search)
{
  const Config& config = search.getConfig();
  return search.isMainSearch() && search.tree().objective().isPlainMapEquation() && !config.recordsTeleportation() && !prefersNumberOfLevels(config) && !search.tree().haveHardPartition();
}

void tuneTree(PartitionSearch& search)
{
  PartitionTree& tree = search.tree();
  constexpr unsigned int minDepth = 3;
  if (tree.maxTreeDepth() < minDepth || !canTuneTree(search))
    return;

  SearchProgress progress("Tune tree");
  const double codelengthBefore = tree.getHierarchicalCodelength();
  double gain = 0.0;
  NodePaths tuned;
  {
    TreeTuner tuner(search);
    gain = tuner.tune();
    if (gain > search.getConfig().minimumCodelengthImprovement)
      tuned = tuner.paths();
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
