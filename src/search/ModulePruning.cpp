/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "SearchLog.h"
#include "../utils/Console.h"
#include "../utils/infomath.h"

#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace infomap {

// not change what the recursion finds below it, the task graph relies on per-module
// independence, and the depth-1 candidates come from the super-level build anyway.
unsigned int PartitionSearch::dissolveUnprofitableModules()
{
  // Both biases charge tree-level costs -- |K - K_pref| on the number of top modules,
  // the depth bias per level created -- that a local gain cannot see. A depth
  // preference with zero strength is a no-op everywhere else and has to be one here.
  const bool depthBiasActive = m_config.preferredNumberOfLevels > 0 && m_config.preferredNumberOfLevelsStrength > 0.0;
  if (m_config.preferredNumberOfModules > 0 || depthBiasActive)
    return 0;

  // Lifting a module's children into its parent must not put leaves beside modules
  // there, so only a module of modules qualifies -- unless it is the parent's only
  // child, in which case the parent simply becomes a leaf module.
  auto isCandidate = [](const InfoNode& m) {
    return !m.isRoot() && !m.isLeaf() && (!m.firstChild->isLeaf() || m.parent->childDegree() == 1);
  };

  // The parent's term with m's children in m's place, priced by the objective on the
  // spliced tree so composed objectives are exact; m's own term disappears.
  auto dissolveGain = [this](InfoNode& m) {
    InfoNode& parent = *m.parent;
    const double before = parent.codelength + m.codelength;
    m.liftChildrenIntoParent();
    const double after = calcCodelength(parent);
    m.restoreLiftedChildren();
    return before - after;
  };

  // Pricing the parent reads all its children, which for the modules under a root with
  // very many of them is quadratic. Most of them do not pay to dissolve, and that shows
  // from the module's own children: the index codebook of the parent changes only by the
  // use of its codewords, whichever the objective is. The entropy correction, left out
  // here, adds to the cost of the codewords lifted. So this is never below the gain, save
  // for rounding.
  std::unordered_map<const InfoNode*, double> codewordUse;
  auto calcCodewordUse = [](const InfoNode& parent) {
    double use = parent.data.exitFlow;
    for (const auto& child : parent)
      use += child.data.enterFlow;
    return use;
  };
  auto upperBoundOfGain = [&](const InfoNode& m) {
    const InfoNode& parent = *m.parent;
    auto known = codewordUse.find(&parent);
    if (known == codewordUse.end())
      known = codewordUse.emplace(&parent, calcCodewordUse(parent)).first;
    const double useBefore = known->second;
    double useAfter = useBefore - m.data.enterFlow;
    double sumEnterLogEnter = 0.0;
    for (const auto& child : m) {
      useAfter += child.data.enterFlow;
      sumEnterLogEnter += infomath::plogp(child.data.enterFlow);
    }
    const double parentDelta = infomath::plogp(useAfter) - infomath::plogp(useBefore) + infomath::plogp(m.data.enterFlow) - sumEnterLogEnter;
    return m.codelength - parentDelta;
  };
  // Has to be smaller than minimumCodelengthImprovement (1e-10 by default). Many modules
  // gain nothing at all, and with a larger margin each of them reads the whole parent.
  constexpr double roundingMargin = 5e-11;

  struct Candidate {
    double gain;
    unsigned int order; // ties go to the earlier offer, so the result is deterministic
    unsigned int version;
    InfoNode* node;
    bool operator<(const Candidate& other) const noexcept
    {
      return gain < other.gain || (gain == other.gain && order > other.order);
    }
  };
  std::priority_queue<Candidate> queue;
  // A node's live entry is the one carrying its current version; older entries are
  // skipped when popped. Erased once the node is destroyed, and nothing allocates an
  // InfoNode during the pass, so a dead pointer can never denote a live node.
  std::unordered_map<InfoNode*, unsigned int> versions;
  unsigned int nextOrder = 0;
  auto offer = [&](InfoNode& m) {
    const unsigned int version = ++versions[&m];
    if (!isCandidate(m))
      return;
    if (!m.firstChild->isLeaf() && upperBoundOfGain(m) < m_config.minimumCodelengthImprovement - roundingMargin) {
#if INFOMAP_CHECK_INVARIANTS
      const double skippedGain = dissolveGain(m);
      if (skippedGain > m_config.minimumCodelengthImprovement)
        throw std::logic_error("PartitionSearch::dissolveUnprofitableModules(): the bound leaves out a module that pays to dissolve");
#endif
      return;
    }
    const double gain = dissolveGain(m);
    if (gain > m_config.minimumCodelengthImprovement)
      queue.push({ gain, nextOrder++, version, &m });
  };

  // Every module term current, root included: the gains read node.codelength.
  // This is calcCodelengthOnTree(), which would read the whole tree once more.
  double codelengthBefore = 0.0;
  std::vector<InfoNode*> modules;
  for (auto& node : m_root.infomapTree()) {
    if (node.isLeaf())
      continue;
    node.codelength = calcCodelength(node);
    codelengthBefore += node.codelength;
    if (!node.isRoot())
      modules.push_back(&node);
  }
  codelengthBefore += calcTreeCodelengthCost(m_root.childDegree());
  // Collected first: offer() splices the chain the tree iterator is walking.
  for (InfoNode* module : modules)
    offer(*module);

  unsigned int numDissolved = 0;
  while (!queue.empty()) {
    const Candidate top = queue.top();
    queue.pop();
    auto live = versions.find(top.node);
    if (live == versions.end() || live->second != top.version)
      continue;
    InfoNode& parent = *top.node->parent;
    top.node->liftChildrenIntoParent();
    top.node->destroyLifted();
    versions.erase(live);
    codewordUse.erase(top.node);
    codewordUse[&parent] = calcCodewordUse(parent);
    parent.codelength = calcCodelength(parent);
    ++numDissolved;

    // The parent's gain reads its new child set; its children's gains read its new term.
    offer(parent);
    std::vector<InfoNode*> children;
    for (auto& child : parent) {
      if (!child.isLeaf())
        children.push_back(&child);
    }
    for (InfoNode* child : children)
      offer(*child);
  }

  if (numDissolved > 0) {
    scoreTree();
    // A dissolved top module lifts its children to the top level.
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
    Console::detail(1, "prune: dissolved {} modules, codelength {} {} {}", numDissolved, logText(codelengthBefore), Console::arrow(), logText(m_hierarchicalCodelength));
  }
  return numDissolved;
}

// The accept test of partitionModuleRecursively, run on a finished tree: does a
// module's sub-tree code better than the module as one leaf module? Flattening a
// module keeps its flow, enter and exit flow, so only its own term and the terms
// below it change, and the number of top modules stays, so --preferred-number-of-
// modules prices both trees alike. The dissolve pass cannot do this: it lifts one
// module of modules at a time, never a module of leaf modules into its parent.
unsigned int PartitionSearch::flattenUnprofitableModules()
{
  // The depth bias keeps levels on purpose without pricing them in the codelength.
  const bool depthBiasActive = m_config.preferredNumberOfLevels > 0 && m_config.preferredNumberOfLevelsStrength > 0.0;
  if (depthBiasActive)
    return 0;

  // Every module term current: the sub-tree sums read node.codelength.
  const double codelengthBefore = calcCodelengthOnTree(m_root, true);

  // Reverse pre-order puts every module after its descendants, so a module is judged
  // on its flattened children, and flattening it only destroys modules already visited.
  std::vector<InfoNode*> modules;
  for (auto& node : m_root.infomapTree()) {
    if (!node.isLeaf() && !node.isRoot())
      modules.push_back(&node);
  }

  unsigned int numFlattened = 0;
  std::vector<InfoNode*> below;
  for (auto moduleIt = modules.rbegin(); moduleIt != modules.rend(); ++moduleIt) {
    InfoNode& module = **moduleIt;
    if (module.isLeafModule())
      continue;

    double subTreeCodelength = 0.0;
    below.clear();
    for (auto& node : module.infomapTree()) {
      if (node.isLeaf())
        continue;
      subTreeCodelength += node.codelength;
      if (&node != &module)
        below.push_back(&node);
    }

    // Lift the deepest first and restore in the opposite order: each lift and its
    // restore then see the same chain.
    for (auto it = below.rbegin(); it != below.rend(); ++it)
      (*it)->liftChildrenIntoParent();
    const double flatCodelength = calcCodelength(module);

    if (flatCodelength < subTreeCodelength - m_config.minimumCodelengthImprovement) {
      for (InfoNode* node : below)
        node->destroyLifted();
      module.codelength = flatCodelength;
      ++numFlattened;
    } else {
      for (InfoNode* node : below)
        node->restoreLiftedChildren();
    }
  }

  if (numFlattened > 0) {
    scoreTree();
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
    Console::detail(1, "prune: flattened {} modules, codelength {} {} {}", numFlattened, logText(codelengthBefore), Console::arrow(), logText(m_hierarchicalCodelength));
  }
  return numFlattened;
}

} // namespace infomap
