/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "TwoLevelSearch.h"
#include "../../core/EdgeScratch.h"
#include "../../core/InfoEdge.h"
#include "../../core/ModuleTree.h"
#include "../../objective/MapEquationBase.h"
#include "../../utils/convert.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../SubModules.h"
#include "../../utils/Console.h"
#include "../../utils/Log.h"
#include "../../utils/format.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace {
  // What each pass of findTopModulesRepeatedly() did, for the log
  class PassLog {
  public:
    void startPass(const PartitionSearch& search, unsigned int level)
    {
      if (m_initialCodelength.empty())
        m_initialCodelength = search.codelengthText();
      if (Log::isVisible(3))
        m_passStart = fmt::format(FMT_STRING("Level {} (codelength: {}): Moving {} nodes..."), level, search.codelengthText(), search.activeNetwork().size());
    }

    void endPass(const PartitionSearch& search, unsigned int numSweeps)
    {
      if (Log::isVisible())
        m_passes.push_back(fmt::format(FMT_STRING("{}*{}"), search.activeNetwork().size(), numSweeps));
      Log::print(3, "{} done! -> codelength {} in {} modules.\n", m_passStart, search.codelengthText(), search.numActiveModules());
    }

    void printSummary(const PartitionSearch& search, unsigned int iteration) const
    {
      const PartitionTree& tree = search.tree();
      Console::detail(1, 2, "iter {}: codelength {} {} {}, {} modules ({} non-trivial); passes ({}*loops): {}", iteration, m_initialCodelength, Console::arrow(), search.codelengthText(), tree.numTopModules(), tree.numNonTrivialTopModules(), "nodes", text::stringify(m_passes, ", "));
    }

  private:
    std::string m_initialCodelength;
    std::string m_passStart;
    std::vector<std::string> m_passes; // "<nodes>*<sweeps>"
  };
} // namespace

void TwoLevelSearch::run()
{
  Console::section("Optimization");
  SearchProgress progress("Two-level");

  findTopModules();
  logStep(progress, m_tree.getOneLevelCodelength());
  tuneTopModules(progress);
  passOnSubModules();
  logResult(progress);
  checkPartitionCodelength(m_tree);

  if (isWorseThanOneModule())
    putAllNodesInOneModule();
  else
    scoreTopModules();
  checkInvariants(m_tree, "the two-level partition");
  observeTree(m_tree, m_tree.getHierarchicalCodelength(), "the two-level partition");
}

void TwoLevelSearch::logStep(SearchProgress& progress, double codelengthBefore) const
{
  progress.addStep(codelengthBefore, m_search.getCodelength());
  progress.update(FMT_STRING("codelength {} · {} modules"), logText(m_search.getCodelength()), m_tree.numTopModules());
}

void TwoLevelSearch::logResult(SearchProgress& progress) const
{
  if (m_tree.numNonTrivialTopModules() != m_tree.numTopModules())
    progress.finish(FMT_STRING("codelength {}, {} modules ({} non-trivial)"), logText(m_search.getCodelength()), m_tree.numTopModules(), m_tree.numNonTrivialTopModules());
  else
    progress.finish(FMT_STRING("codelength {}, {} modules"), logText(m_search.getCodelength()), m_tree.numTopModules());
}

double TwoLevelSearch::codelengthToBeat(double codelength) const
{
  return codelength - std::max(m_config.minimumCodelengthImprovement, m_tree.getOneLevelCodelength() * m_config.minimumRelativeTuneIterationImprovement);
}

void TwoLevelSearch::passOnSubModules()
{
  m_search.subModules() = SubModules(m_subModules.subModuleOfEachLeaf());
  m_subModules.clear();
}

void TwoLevelSearch::tuneTopModules(SearchProgress& progress)
{
  double codelength = m_search.getCodelength();
  bool doFineTune = true;
  bool haveCoarseTuned = false;
  while (m_tree.numTopModules() > 1 && m_tuneIterationIndex + 1 != m_config.tuneIterationLimit) {
    ++m_tuneIterationIndex;
    if (doFineTune) {
      tuneAndMerge("fine-tune", &TwoLevelSearch::fineTune);
    } else {
      haveCoarseTuned = true;
      if (!m_config.noCoarseTune)
        tuneAndMerge("coarse-tune", &TwoLevelSearch::coarseTune);
    }

    const double codelengthBefore = codelength;
    if (m_search.getCodelength() < codelengthToBeat(codelength)) {
      codelength = m_search.getCodelength();
    } else if (haveCoarseTuned) {
      // Neither fine-tuning nor coarse-tuning shortens the code any more
      if (!m_search.isMainSearch() || mergeSuperModules() == 0)
        break;
      // Tuning starts over from the merged modules
      codelength = m_search.getCodelength();
      haveCoarseTuned = false;
      doFineTune = false; // Changed below, so fine-tune next
    }
    logStep(progress, codelengthBefore);
    doFineTune = !doFineTune;
  }
  m_fineTuned = {};
}

void TwoLevelSearch::tuneAndMerge(const char* name, unsigned int (TwoLevelSearch::*tune)())
{
  Log::write(3, "\n");
  const unsigned int numEffectiveLoops = (this->*tune)();
  if (numEffectiveLoops == 0) {
    Console::detail(1, 3, "{}: no improvement", name);
    return;
  }
  Console::detail(1, 3, "{}: done in {} effective loops {} codelength {}, {} modules", name, numEffectiveLoops, Console::arrow(), m_search.codelengthText(), m_tree.numTopModules());
  findTopModulesRepeatedly();
}

bool TwoLevelSearch::isWorseThanOneModule() const
{
  if (m_config.preferModularSolution || m_tree.preferredNumberOfModules() > 0 || m_search.getCodelength() <= m_tree.getOneLevelCodelength())
    return false;
  // Modules of single nodes often tie with one module up to rounding, and are kept. They can
  // only be worse without links under --regularized, and with meta data, as they score 0 on the
  // term for it. There, only a margin beyond the rounding counts.
  const bool isRegularizedWithoutLinks = m_config.usesRegularizedFlow() && !m_tree.networkHasLinks();
  const bool isWorseWithMetaData = m_search.isMainSearch() && m_config.haveMetaData() && m_search.getCodelength() > m_tree.getOneLevelCodelength() + m_config.minimumCodelengthImprovement;
  return m_tree.haveNonTrivialModules() || isRegularizedWithoutLinks || isWorseWithMetaData;
}

void TwoLevelSearch::putAllNodesInOneModule()
{
  Console::detail(1, "worse codelength than one-level, putting all nodes in one module");
  m_tree.putAllNodesInOneModule(m_tree.getOneLevelCodelength());

  // The run reports the index and meta-data codelengths of the objective, so give it the terms
  // of one module too. Of a search within the tree, only the tree and its codelengths are read.
  if (m_search.isMainSearch()) {
    m_search.setActiveNetworkFromLeafs();
    m_search.initPartitionFrom(std::vector<unsigned int>(m_tree.numLeafNodes(), 0));
  }
}

void TwoLevelSearch::scoreTopModules()
{
  if (indexTwoLevelTree()) {
    for (InfoNode& module : m_tree.root())
      module.setCodelength(m_tree.calcCodelength(module));
  } else {
    indexLeafModules();
    m_tree.calcCodelengthOnTree(m_tree.root(), false);
  }
  m_tree.root().setCodelength(m_search.getIndexCodelength());
  m_tree.setHierarchicalCodelength(m_search.getCodelength());
}

SweepRules TwoLevelSearch::sweepRules()
{
  SweepRules rules;
  rules.maxSweeps = m_config.coreLoopLimit;
  constexpr unsigned int minRandomLimit = 2;
  if (m_config.randomizeCoreLoopLimit && m_config.coreLoopLimit >= minRandomLimit)
    rules.maxSweeps = m_search.random().randInt(minRandomLimit, m_config.coreLoopLimit);
  if (m_aggregationLevel > 0)
    rules.maxSweeps = 20;

  // In the first sweeps of a search that tunes afterwards. The merges that follow move what is
  // left over in whole modules, and tuning goes back to the nodes, so sweeping on here gains
  // less than it costs.
  if (isFirstLoop() && m_config.tuneIterationLimit != 1) {
    rules.joinedNodesStayAtFirst = true;
    // State networks do not gain on average from moving joined nodes again, and single ones get
    // longer codes, so there they stay in every sweep.
    if (m_config.haveMemory() && !m_config.isMultilayerNetwork())
      rules.joinedNodesAlwaysStay = true;
    else
      rules.maxSweeps = std::min(rules.maxSweeps, 4u);
  }

  // Only when fine-tuning leaf nodes in the modules of a finished pass: starting one from the
  // immature partition of the first pass can sweep the whole network into one module.
  rules.mayStartNoiseModule = isFullNetwork() && m_tuneIterationIndex > 0 && m_search.activeNetwork().size() == m_tree.numLeafNodes();
  return rules;
}

void TwoLevelSearch::findTopModules()
{
  // A single node is never moved, so it is put in a module of its own here, like every node of a
  // larger network. That also gives the objective its terms.
  if (m_tree.numTopModules() == 1 && !m_tree.haveModules()) {
    startPass();
    m_search.consolidateModules(OldModules::Keep);
  }
  if (m_config.multilayerLayerwiseStart && m_tree.haveVirtualLeafEdges() && !m_tree.haveModules())
    findTopModulesWithinLayers();
  if (m_tree.objective().startsSimplified() && !m_tree.haveModules())
    findTopModulesSimplified();
  findTopModulesRepeatedly();
}

void TwoLevelSearch::findTopModulesRepeatedly()
{
  Log::print(3, "\nIteration {}:\n", m_tuneIterationIndex + 1);
  PassLog passes;
  const bool startsFromLeafNodes = m_tuneIterationIndex == 0 && m_search.isMainSearch() && !m_tree.haveModules();
  const unsigned int maxLevels = m_config.levelAggregationLimit == 0 ? std::numeric_limits<unsigned int>::max() : m_config.levelAggregationLimit;
  unsigned int numLevels = m_tree.depthOfFirstLeaf() - 1;
  m_aggregationLevel = startsFromGivenModules() ? 1 : 0;
  ModulesAbove modulesAbove;

  while (m_tree.numTopModules() > 1 && numLevels != maxLevels) {
    startPass();
    passes.startPass(m_search, numLevels + 1);
    const unsigned int numSweeps = m_search.optimizer().optimizeActiveNetwork(sweepRules());
    passes.endPass(m_search, numSweeps);

    if (m_tree.haveModules() && !isPassWorthKeeping()) {
      undoPass();
      break;
    }
    m_search.consolidateModules(m_tree.haveModules() ? OldModules::Replace : OldModules::Keep);
    checkInvariants(m_tree, "consolidating modules");
    ++numLevels;
    ++m_aggregationLevel;

    const bool wasFirstPassOverLeafNodes = startsFromLeafNodes && numLevels == 1;
    if (wasFirstPassOverLeafNodes && maxLevels != 1 && shouldSearchAboveTopModules())
      modulesAbove = searchAboveTopModules();
  }
  m_aggregationLevel = 0;

  // Shorter by what a tune iteration must gain, so that rounding does not decide
  if (modulesAbove.codelength < codelengthToBeat(m_search.getCodelength())) {
    // The merge levels run again from there, and the tuning follows as usual
    replaceTopModulesBy(modulesAbove);
    findTopModulesRepeatedly();
    return;
  }
  m_search.gatherTopModules();
  m_tree.updateNumNonTrivialTopModules();
  passes.printSummary(m_search, m_tuneIterationIndex + 1);
}

// Modules from a cluster file or an initial partition take the place of the modules that
// the first pass over the leaf nodes would have built, so moving them is a merge level: no
// first-loop rule, and the merge levels' pass limit. Only singleton start modules are leaves.
bool TwoLevelSearch::startsFromGivenModules() const
{
  return m_tuneIterationIndex == 0 && m_search.isMainSearch() && m_tree.haveModules() && m_tree.numTopModules() < m_tree.numLeafNodes();
}

void TwoLevelSearch::startPass()
{
  if (m_tree.haveModules())
    m_search.setActiveNetworkFromChildrenOfRoot();
  else
    m_search.setActiveNetworkFromLeafs();
  m_search.initActivePartition();
}

bool TwoLevelSearch::isPassWorthKeeping() const
{
  // A pass that merges nothing leaves the partition as it was, but rescoring it can shave a few
  // ULPs off the codelength, which would count as an improvement and buy another identical pass.
  // Metadata rescoring can drift down indefinitely, so such a pass always ends here.
  const bool mergedNothing = m_search.numActiveModules() == m_search.activeNetwork().size();
  // A merge level that puts every module of the main search in one module would end the
  // search: the tune iterations only run on two or more modules. On networks with a few
  // large groups and heavy mixing, one module is shorter than the modules this level
  // starts from but longer than the groups, which tuning those modules can reach. So the
  // main search keeps the modules, unless they are all single nodes, and tunes on. The
  // end of run() still returns one module if that is shorter.
  const bool collapsedToOneModule = m_search.isMainSearch() && m_search.numActiveModules() == 1 && m_tree.numTopModules() < m_tree.numLeafNodes();
  return !mergedNothing && !collapsedToOneModule && m_search.optimizer().hasImprovedSinceConsolidated();
}

void TwoLevelSearch::undoPass()
{
  m_search.optimizer().restoreConsolidatedCodelength();
  Log::print(3, "-> Restored to codelength {} in {} modules.\n", m_search.codelengthText(), m_tree.numTopModules());
}

// The first pass joins the leaf nodes in small modules, and the levels that follow merge
// those as long as each merge shortens the code. Where the small modules give a longer
// code than one module, the first pass has found little of the structure, and merging
// its modules one at a time can stall far above the modules of the network. There the
// search also looks for modules above the small modules, all of them at once.
//
// Recorded teleportation counts the steps that teleport as flow between the small
// modules, which alone gives them a longer code than one module on most networks. The
// sign says nothing there, so the search is left as it is.
bool TwoLevelSearch::shouldSearchAboveTopModules() const
{
  return !m_config.recordsTeleportation() && m_search.getCodelength() > m_tree.getOneLevelCodelength();
}

TwoLevelSearch::ModulesAbove TwoLevelSearch::searchAboveTopModules()
{
  ModulesAbove above;
  if (!canHaveSuperModules())
    return above;

  // The search moves the modules as nodes of their own network and counts only the flow
  // between them, as the multilevel search does for the levels above the top modules. One
  // fine-tuning of it is enough: the nodes are tuned in this search, from its modules.
  const unsigned int onlyFineTune = 2;
  const SuperModules found = [&] {
    const ModuleTree::LentModuleEdges lentEdges(m_tree.moduleTree());
    return searchSuperModules(m_search, true, onlyFineTune);
  }();
  if (found.isTrivial())
    return above;

  above.modules = topModuleOfEachLeaf();
  for (auto& module : above.modules)
    module = found.superModules[module];
  above.numModules = found.numSuperModules;

  // What the modules above cost as modules of this search. The next merge level starts
  // from the top modules again.
  m_search.setActiveNetworkFromChildrenOfRoot();
  m_search.initPartitionFrom(found.superModules);
  above.codelength = m_search.getCodelength();
  return above;
}

void TwoLevelSearch::replaceTopModulesBy(const ModulesAbove& above)
{
  Console::detail(1, 3, "modules above the first pass: codelength {} in {} modules, shorter than {} in {} from the merge levels", logText(above.codelength), above.numModules, logText(m_search.getCodelength()), m_tree.numTopModules());
  m_search.setActiveNetworkFromLeafs();
  m_search.initPartitionFrom(above.modules);
  rebuildTopModules("moving the leaf nodes to the modules above the first pass");
}

// The first part of a search with --multilayer-layerwise-start: find modules as
// findTopModulesRepeatedly() does, but let a node join the modules of its own layer only.
//
// A state node has links to its own layer, which are its intra-layer links, and by
// relaxation to the other layers of its physical node. While every module lies within one
// layer, all flow between a node and a module of its layer is on the intra-layer links, so
// they price a move exactly: every other link leaves the node's module before the move and
// after it, and that flow is in the node's enter and exit flow already. A sweep then reads
// the intra-layer links instead of that many links times the number of layers.
//
// The modules found have the edges of their layers only. They are built again from the
// leaf nodes with all edges, for the search to go on from them across the layers.
void TwoLevelSearch::findTopModulesWithinLayers()
{
  {
    const PartitionTree::WithinLayers withinLayers(m_tree);
    findTopModulesRepeatedly();
  }
  Console::detail(1, 2, "within the layers: codelength {}, {} modules", text::stringify(m_tree.objective()), m_tree.numTopModules());

  const double codelengthWithinLayers = m_search.getCodelength();
  moveLeafNodesToTopModules();
  // The same modules, now priced on all edges
  checkCodelength(m_tree, codelengthWithinLayers, m_search.getCodelength(), "the search within the layers");
  rebuildTopModules("the search within the layers");
}

// The first part of a search with an objective that starts simplified: find modules as
// findTopModulesRepeatedly() does, but for the simpler objective. If that finds one module only,
// the search starts from the single nodes after all, as the full objective can call for smaller ones.
void TwoLevelSearch::findTopModulesSimplified()
{
  MapEquationBase& objective = m_tree.objective();
  objective.startSimplified(m_tree.root());
  findTopModulesRepeatedly();
  objective.endSimplified();
  Console::detail(1, 2, "with the simplified objective: {} modules", m_tree.numTopModules());

  if (m_tree.numTopModules() > 1) {
    moveLeafNodesToTopModules();
    rebuildTopModules("the search with the simplified objective");
  } else {
    m_tree.root().removeModulesOf(m_tree.leafNodes());
    checkInvariants(m_tree, "the search with the simplified objective");
  }
}

void TwoLevelSearch::numberTopModules() noexcept
{
  unsigned int moduleIndex = 0;
  for (InfoNode& module : m_tree.root())
    module.index = moduleIndex++;
}

std::vector<unsigned int> TwoLevelSearch::topModuleOfEachLeaf()
{
  numberTopModules();
  const auto& leafNodes = m_tree.leafNodes();
  std::vector<unsigned int> modules(leafNodes.size());
  std::transform(leafNodes.begin(), leafNodes.end(), modules.begin(), [](const InfoNode* leaf) { return leaf->parent()->index; });
  return modules;
}

std::vector<unsigned int> TwoLevelSearch::moduleOfEachActiveNode() const
{
  const auto& network = m_search.activeNetwork();
  std::vector<unsigned int> modules(network.size());
  std::transform(network.begin(), network.end(), modules.begin(), [](const InfoNode* node) { return node->index; });
  return modules;
}

void TwoLevelSearch::moveLeafNodesToTopModules()
{
  m_search.setActiveNetworkFromLeafs();

  std::vector<FlowData> moduleFlow;
  moduleFlow.reserve(m_tree.numTopModules());
  for (const InfoNode& module : m_tree.root())
    moduleFlow.push_back(module.flowData());

  m_search.initPartitionFrom(topModuleOfEachLeaf(), moduleFlow);
}

void TwoLevelSearch::rebuildTopModules(const char* step)
{
  m_tree.root().removeModulesOf(m_tree.leafNodes());
  m_search.consolidateModules(OldModules::Keep);
  checkInvariants(m_tree, step);
}

bool TwoLevelSearch::indexTwoLevelTree() noexcept
{
  numberTopModules();
  m_tree.root().index = 0;
  for (InfoNode* leaf : m_tree.leafNodes()) {
    if (leaf->parent()->parent() != &m_tree.root())
      return false;
    leaf->index = leaf->parent()->index;
  }
  return true;
}

void TwoLevelSearch::indexLeafModules() noexcept
{
  unsigned int moduleIndex = 0;
  for (InfoNode& module : m_tree.root().modules()) {
    module.index = moduleIndex;
    if (!module.isLeafModule())
      continue;
    for (InfoNode& node : module)
      node.index = moduleIndex;
    ++moduleIndex;
  }
}

void TwoLevelSearch::requireTwoLevelTree(const char* function) const
{
  if (m_tree.depthOfFirstLeaf() != 2)
    throw std::logic_error(fmt::format(FMT_STRING("TwoLevelSearch::{}() called but the tree is not two-level"), function));
}

unsigned int TwoLevelSearch::fineTune()
{
  requireTwoLevelTree("fineTune");

  moveLeafNodesToTopModules();

  Log::print(3, " -> moved to codelength {} in {} existing modules. Try tuning...\n", m_search.codelengthText(), m_search.numActiveModules());

  leaveOutSettledLeafs();
  const unsigned int numEffectiveLoops = m_search.optimizer().optimizeActiveNetwork(sweepRules());
  rememberFineTuned();
  if (numEffectiveLoops == 0) {
    // Also after a gain below the threshold, as the tree does not get the moves behind it
    m_search.optimizer().restoreConsolidatedCodelength();
    Log::write(4, "Fine-tune didn't improve solution, restoring last.\n");
  } else {
    rebuildTopModules("fine-tuning");
    Log::print(4, "Fine-tune done in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, m_search.codelengthText(), m_tree.numTopModules());
  }

  return numEffectiveLoops;
}

void TwoLevelSearch::rememberFineTuned()
{
  m_fineTuned.modules.store(moduleOfEachActiveNode());
  m_fineTuned.isUnsettled = m_search.optimizer().nodesToVisit();
}

void TwoLevelSearch::leaveOutSettledLeafs()
{
  if (m_fineTuned.modules.empty())
    return;
  const auto modules = moduleOfEachActiveNode();
  const auto sameModules = m_fineTuned.modules.findSameModules(modules);
  const auto isChanged = [&](unsigned int module) { return sameModules[module] == ModuleSnapshot::none(); };
  const auto isBesideChanged = [&](EdgeRange edges) {
    return std::any_of(edges.begin(), edges.end(), [&](const InfoEdge& e) { return isChanged(m_tree.leafNodes()[e.neighbour]->index); });
  };
  EdgeScratch edgeScratch;
  std::vector<bool> toVisit(m_tree.numLeafNodes());
  for (unsigned int i = 0; i < m_tree.numLeafNodes(); ++i) {
    InfoNode& leaf = *m_tree.leafNodes()[i];
    toVisit[i] = isChanged(modules[i]) || m_fineTuned.isUnsettled[i]
        || isBesideChanged(m_tree.outEdges(leaf, edgeScratch)) || isBesideChanged(m_tree.inEdges(leaf, edgeScratch));
  }
  m_search.optimizer().setNodesToVisit(toVisit);
}

unsigned int TwoLevelSearch::coarseTune()
{
  requireTwoLevelTree("coarseTune");

  Log::write(4, "Coarse-tune...\nPartition each module in sub-modules for coarse tune...\n");
  const Log::ScopedMute mute;
  m_subModules.searchTopModules();
  replaceTopModulesBySubModules();

  // Put the sub-modules in the modules they were in, and move them from there
  const FormerModules former = formerModules();
  m_search.setActiveNetworkFromChildrenOfRoot();
  m_search.initPartitionFrom(former.modules, former.flow);
  const double formerCodelength = m_search.getCodelength();
  Log::print(4, "Tune sub-modules from codelength {} in {} modules... \n", m_search.codelengthText(), m_search.numActiveModules());
  unsigned int numEffectiveLoops = m_search.optimizer().optimizeActiveNetwork(sweepRules());
  Log::print(4, "Tuned sub-modules in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, m_search.codelengthText(), m_search.numActiveModules());

  // A loop that doesn't shorten the code has still moved sub-modules, and can lengthen it
  // by more than the loops before it gained.
  if (numEffectiveLoops == 0 || m_search.getCodelength() > formerCodelength) {
    numEffectiveLoops = 0;
    m_search.initPartitionFrom(former.modules, former.flow);
    Log::write(4, "Coarse-tune didn't improve solution, restoring last.\n");
  }
  m_search.consolidateModules(OldModules::Replace);
  checkInvariants(m_tree, "coarse-tuning");
  Log::print(4, "Consolidated tuned sub-modules to codelength {} in {} modules.\n", m_search.codelengthText(), m_tree.numTopModules());
  return numEffectiveLoops;
}

// The sub-modules keep the index of the module they were in
void TwoLevelSearch::replaceTopModulesBySubModules()
{
  m_search.setActiveNetworkFromLeafs();
  m_search.initPartitionFrom(m_subModules.subModuleOfEachLeaf());
  m_search.consolidateModules(OldModules::Replace);
  Log::print(4, "Consolidated {} sub-modules to codelength {}\n", m_tree.numTopModules(), m_search.codelengthText());
}

TwoLevelSearch::FormerModules TwoLevelSearch::formerModules() const
{
  FormerModules former;
  former.modules.reserve(m_tree.numTopModules());
  for (const InfoNode& subModule : m_tree.root())
    former.modules.push_back(subModule.index);
  former.flow.reserve(m_subModules.modules().size());
  for (const auto& module : m_subModules.modules())
    former.flow.push_back(module.data);
  return former;
}

// Fine-tuning and coarse-tuning move one node or one sub-module at a time, and the merge
// levels one module at a time. All of them stop where no single move shortens the code,
// also when putting several modules together at once would: pieces of one large sparse
// group each lose by joining a single other piece and gain by all joining. The super-module
// search sees that structure, since it searches the network of modules for an index
// codebook above them. Here its super modules are only candidates: each is priced as one
// module of the two-level code, and kept if that code gets shorter.
unsigned int TwoLevelSearch::mergeSuperModules()
{
  requireTwoLevelTree("mergeSuperModules");
  if (!canHaveSuperModules())
    return 0;

  // A two-level search has no super levels, so its search leaves out the modules without links to
  // other modules, which are most of the modules in a network of many small components.
  SuperModules found = searchSuperModules(m_search, m_config.twoLevel);
  unsigned int numMerged = 0;
  if (found.isTrivial())
    Console::detail(1, 3, "super-merge: no non-trivial super modules found");
  else
    numMerged = mergeWhereShorter(found);

  // A multilevel search starts its super levels from this search if nothing merges here:
  // the modules are then the ones it would search again, with the same result.
  if (numMerged == 0 && !m_config.twoLevel)
    m_superModules = std::move(found);
  return numMerged;
}

unsigned int TwoLevelSearch::mergeWhereShorter(const SuperModules& found)
{
  startPass();
  const double codelengthBefore = m_search.getCodelength();
  // A multilevel search can instead keep the modules and put the super module above them
  // as a level of the hierarchy, which it tries next. There the merge is only for a super
  // module that codes shorter as one module than as its modules with an index codebook
  // above them: once some super modules are merged, the search for that level may no
  // longer find the others.
  const unsigned int numMerged = m_search.optimizer().mergeActiveNodeGroups(found.superModules, m_config.twoLevel ? nullptr : &found.superModuleCodelengths);
  // Tuning starts over after a merge, so the merges together must gain what a tune iteration
  // must gain to count as an improvement. Below that the search ends with the modules it has.
  if (numMerged == 0 || m_search.getCodelength() >= codelengthToBeat(codelengthBefore)) {
    if (numMerged > 0)
      m_search.initActivePartition();
    m_search.optimizer().restoreConsolidatedCodelength();
    Console::detail(1, 3, "super-merge: no improvement from {} super modules", found.numSuperModules);
    return 0;
  }

  // Apply the kept merges to a fresh partition, so that the codelength terms carry no
  // rounding from the merges that were tried and undone.
  m_search.initPartitionFrom(moduleOfEachActiveNode());
  m_search.consolidateModules(OldModules::Replace);
  checkInvariants(m_tree, "merging super modules");
  m_tree.updateNumNonTrivialTopModules();
  Console::detail(1, 3, "super-merge: merged the modules of {} super modules {} codelength {}, {} modules", numMerged, Console::arrow(), m_search.codelengthText(), m_tree.numTopModules());
  return numMerged;
}

} // namespace infomap
