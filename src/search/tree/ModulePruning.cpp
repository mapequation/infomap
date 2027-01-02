/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModulePruning.h"
#include "../../config/Config.h"
#include "../../core/InfoNode.h"
#include "../../objective/MapEquationBase.h"
#include "../PartitionTree.h"
#include "../PreferredLevels.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../../utils/Console.h"

#include <algorithm>
#include <iterator>
#include <numeric>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace infomap {

namespace {
  /**
   * Dissolves modules one by one, the one that shortens the code the most first.
   *
   * A module that is dissolved gives its children to its parent. That changes what the modules
   * around it gain, so those are offered again.
   */
  class ModuleDissolver {
  public:
    ModuleDissolver(const PartitionTree& tree, double minGain) : m_tree(tree), m_minGain(minGain) {}

    // The modules need to have their codelength
    unsigned int dissolve(const std::vector<InfoNode*>& modules)
    {
      for (InfoNode* module : modules)
        offer(*module);

      unsigned int numDissolved = 0;
      while (!m_queue.empty()) {
        const Candidate best = m_queue.top();
        m_queue.pop();
        const auto offered = m_lastOffer.find(best.module);
        if (offered == m_lastOffer.end() || offered->second != best.offer)
          continue; // It is gone, or was offered again
        m_lastOffer.erase(offered);
        dissolve(*best.module);
        ++numDissolved;
      }
      return numDissolved;
    }

  private:
    struct Candidate {
      double gain;
      unsigned int offer;
      InfoNode* module;
      // Among equal gains the first one offered comes first, so that the result is always the same
      bool operator<(const Candidate& other) const noexcept { return gain < other.gain || (gain == other.gain && offer > other.offer); }
    };

    void dissolve(InfoNode& module)
    {
      InfoNode& parent = *module.parent();
      m_codewordUse.erase(&module);
      module.liftChildrenIntoParent(); // and drop the module
      m_codewordUse[&parent] = calcCodewordUse(parent);
      parent.setCodelength(m_tree.calcCodelength(parent));

      // The gain of the parent depends on its children, and theirs on its codelength. They are
      // listed first, as an offer moves them for a while.
      offer(parent);
      std::vector<InfoNode*> subModules;
      for (InfoNode& child : parent) {
        if (!child.isLeaf())
          subModules.push_back(&child);
      }
      for (InfoNode* subModule : subModules)
        offer(*subModule);
    }

    void offer(InfoNode& module)
    {
      const unsigned int offer = ++m_numOffers;
      m_lastOffer[&module] = offer;
      if (!canDissolve(module))
        return;
      if (!module.firstChild()->isLeaf() && calcUpperBoundOfGain(module) < m_minGain - roundingMargin) {
#if INFOMAP_CHECK_INVARIANTS
        if (calcGain(module) > m_minGain)
          throw std::logic_error("ModuleDissolver::offer(): the bound leaves out a module that pays to dissolve");
#endif
        return;
      }
      const double gain = calcGain(module);
      if (gain > m_minGain)
        m_queue.push({ gain, offer, &module });
    }

    // No leaf nodes may end beside modules, so it takes a module of modules, or one that is
    // alone in its parent, which then becomes a leaf module
    static bool canDissolve(const InfoNode& module)
    {
      return !module.isRoot() && !module.isLeaf() && (!module.firstChild()->isLeaf() || module.parent()->childDegree() == 1);
    }

    // Prices the tree with the module dissolved, so it holds for every objective
    double calcGain(InfoNode& module) const
    {
      const InfoNode& parent = *module.parent();
      const double before = parent.codelength() + module.codelength();
      LiftedModule lifted = module.liftChildrenIntoParent();
      const double after = m_tree.calcCodelength(parent);
      lifted.restore();
      return before - after;
    }

    // Pricing the parent reads all its children, which is quadratic in the number of modules
    // under a root with very many of them. Most do not pay to dissolve, and that shows from the
    // module's own children: the index codebook of the parent changes only by the use of its
    // codewords, whichever the objective is. The entropy correction, left out here, adds to the
    // cost of the codewords lifted. So this is never below the gain, save for rounding.
    double calcUpperBoundOfGain(const InfoNode& module)
    {
      const MapEquationBase& objective = m_tree.objective();
      const InfoNode& parent = *module.parent();
      auto known = m_codewordUse.find(&parent);
      if (known == m_codewordUse.end())
        known = m_codewordUse.emplace(&parent, calcCodewordUse(parent)).first;
      const double useBefore = known->second;
      double useAfter = useBefore - module.data.enterFlow;
      double sumEnterLogEnter = 0.0;
      for (const InfoNode& child : module) {
        useAfter += child.data.enterFlow;
        sumEnterLogEnter += objective.plogpOfEnterFlow(child);
      }
      const double parentDelta = objective.plogpOfCodewordUse(useAfter) - objective.plogpOfCodewordUse(useBefore) + objective.plogpOfEnterFlow(module) - sumEnterLogEnter;
      return module.codelength() - parentDelta;
    }

    // Of the index codebook of a module
    static double calcCodewordUse(const InfoNode& module)
    {
      return std::accumulate(module.begin(), module.end(), module.data.exitFlow, [](double use, const InfoNode& child) { return use + child.data.enterFlow; });
    }

    // Has to be smaller than minimumCodelengthImprovement (1e-10 by default). Many modules
    // gain nothing at all, and with a larger margin each of them reads the whole parent.
    static constexpr double roundingMargin = 5e-11;

    const PartitionTree& m_tree;
    double m_minGain;
    std::priority_queue<Candidate> m_queue;
    unsigned int m_numOffers = 0;
    // The number of the last offer of each module left. No node is made here, so the address of
    // a module that is gone is never that of another one.
    std::unordered_map<const InfoNode*, unsigned int> m_lastOffer;
    std::unordered_map<const InfoNode*, double> m_codewordUse; // Of the parents seen
  };
} // namespace

// Runs after the recursive search and not within it, where each module is searched on its own and
// none may change its parent.
unsigned int dissolveUnprofitableModules(PartitionTree& tree)
{
  const Config& config = tree.config();
  // Both preferences charge for the shape of the whole tree, which the gain of one module does
  // not show
  if (tree.preferredNumberOfModules() > 0 || prefersNumberOfLevels(config))
    return 0;

  // As tree.calcCodelengthOnTree(), which would read the whole tree once more
  double codelengthBefore = 0.0;
  std::vector<InfoNode*> modules;
  for (InfoNode& module : tree.root().modules()) {
    module.setCodelength(tree.calcCodelength(module));
    codelengthBefore += module.codelength();
    if (!module.isRoot())
      modules.push_back(&module);
  }
  codelengthBefore += tree.calcTreeCodelengthCost(tree.root().childDegree());

  const unsigned int numDissolved = ModuleDissolver(tree, config.minimumCodelengthImprovement).dissolve(modules);
  if (numDissolved > 0) {
    tree.scoreTree();
    tree.updateNumNonTrivialTopModules();
    observeTree(tree, tree.getHierarchicalCodelength(), "dissolving modules");
    Console::detail(1, "prune: dissolved {} modules, codelength {} {} {}", numDissolved, logText(codelengthBefore), Console::arrow(), logText(tree.getHierarchicalCodelength()));
  }
  return numDissolved;
}

namespace {
  // Whether the module got shorter without the modules below it, which are gone then
  bool flattenIfShorter(PartitionTree& tree, InfoNode& module)
  {
    double subTreeCodelength = 0.0;
    std::vector<InfoNode*> below;
    for (InfoNode& node : module.modules()) {
      subTreeCodelength += node.codelength();
      if (&node != &module)
        below.push_back(&node);
    }

    // Lift the deepest first and restore in the opposite order: each lift and its
    // restore then see the same chain.
    std::vector<LiftedModule> lifted;
    lifted.reserve(below.size());
    std::transform(below.rbegin(), below.rend(), std::back_inserter(lifted), [](InfoNode* node) { return node->liftChildrenIntoParent(); });
    const double flatCodelength = tree.calcCodelength(module);

    if (flatCodelength < subTreeCodelength - tree.config().minimumCodelengthImprovement) {
      module.setCodelength(flatCodelength);
      return true;
    }
    std::for_each(lifted.rbegin(), lifted.rend(), [](LiftedModule& children) { children.restore(); });
    return false;
  }
} // namespace

// The accept test of the recursive search, run on a finished tree: does a
// module's sub-tree code better than the module as one leaf module? Flattening a
// module keeps its flow, enter and exit flow, so only its own term and the terms
// below it change, and the number of top modules stays, so --preferred-number-of-
// modules prices both trees alike. The dissolve pass cannot do this: it lifts one
// module of modules at a time, never a module of leaf modules into its parent.
unsigned int flattenUnprofitableModules(PartitionTree& tree)
{
  // The levels can be there because they were asked for
  if (prefersNumberOfLevels(tree.config()))
    return 0;

  // Every module term current: the sub-tree sums read node.codelength.
  const double codelengthBefore = tree.calcCodelengthOnTree(tree.root(), true);

  // Reverse pre-order puts every module after its descendants, so a module is judged
  // on its flattened children, and flattening it only destroys modules already visited.
  std::vector<InfoNode*> modules;
  for (InfoNode& module : tree.root().modules()) {
    if (!module.isRoot())
      modules.push_back(&module);
  }

  unsigned int numFlattened = 0;
  for (auto module = modules.rbegin(); module != modules.rend(); ++module) {
    if (!(*module)->isLeafModule() && flattenIfShorter(tree, **module))
      ++numFlattened;
  }

  if (numFlattened > 0) {
    tree.scoreTree();
    tree.updateNumNonTrivialTopModules();
    observeTree(tree, tree.getHierarchicalCodelength(), "flattening modules");
    Console::detail(1, "prune: flattened {} modules, codelength {} {} {}", numFlattened, logText(codelengthBefore), Console::arrow(), logText(tree.getHierarchicalCodelength()));
  }
  return numFlattened;
}

} // namespace infomap
