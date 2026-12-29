/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarSearch.h"
#include "ColumnarHierarchy.h"
#include "ColumnarInput.h"
#include "LevelDissolution.h"
#include "ModulePaths.h"
#include "PartitionSearch.h"
#include "StackNodes.h"
#include "SubPartition.h"
#include "../config/Config.h"
#include "../core/InfoNode.h"
#include "../objective/PreferredModulesCorrection.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/Random.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  unsigned long drawSeed(Random& random) { return static_cast<unsigned long>(random.randInt(0, std::numeric_limits<int>::max())); }

  // For the searches after the trials: another one than any trial has
  unsigned long seedAfterTrials(const Config& config) { return config.seedToRandomNumberGenerator + 0x9e3779b9UL; }

  HierarchyOptions hierarchyOptions(const Config& config)
  {
    HierarchyOptions options;
    options.isNonRedundant = config.nonRedundant;
    if (config.tuneIterationLimit > 0)
      options.maxSweeps = static_cast<int>(std::min<unsigned int>(config.tuneIterationLimit, HierarchyTuner::noLimit));
    // The default of the flag is for the tree engine, and is too small to stop these sweeps. So it
    // counts only if it is given, on the command line or as another value through the library.
    static const double flagDefault = Config().minimumRelativeTuneIterationImprovement;
    if (config.isOptionGiven("tune-iteration-relative-threshold") || config.minimumRelativeTuneIterationImprovement != flagDefault)
      options.minSweepGain = config.minimumRelativeTuneIterationImprovement;
    return options;
  }

} // namespace

ColumnarSearch::ColumnarSearch(PartitionSearch& search, const ColumnarInput& input)
    : m_search(search), m_config(search.getConfig()), m_input(input) {}

ColumnarSearch::~ColumnarSearch() = default;

void ColumnarSearch::releaseStack() { m_hierarchy.reset(); }

std::unique_ptr<ColumnarHierarchy> ColumnarSearch::makeHierarchy(unsigned long seed) const
{
  return std::make_unique<ColumnarHierarchy>(makeColumnarProblem(m_search, m_input, seed), hierarchyOptions(m_config));
}

std::unique_ptr<ColumnarHierarchy> ColumnarSearch::makeHierarchyOf(const NodePaths& tree) const
{
  auto hierarchy = makeHierarchy(seedAfterTrials(m_config));
  const ModulePaths paths = modulePathsOf(tree, m_search.leafNodes());
  if (paths.empty() || !hierarchy->setPartition(paths))
    return nullptr;
  return hierarchy;
}

// ===================================================
// Search
// ===================================================

void ColumnarSearch::run(bool flatFirst)
{
  Console::detail(1, "columnar partition (--columnar)");

  // The one of the last trial is released first, so that there is only one at a time
  const unsigned long seed = drawSeed(m_search.random());
  m_stackHasTree = false;
  m_hierarchy = nullptr;
  m_hierarchy = makeHierarchy(seed);

  const double given = startFromGivenPartition();
  const bool isGiven = given < std::numeric_limits<double>::max();
  auto progress = Console().progress("Columnar");
  progress.update("working…");
  if (isGiven)
    m_hierarchy->improveGiven(m_config.twoLevel);
  else
    optimize(flatFirst);
  m_hierarchy->twoLevel().mover().releaseBuffers();
  m_regroupEscalated = m_hierarchy->twoLevel().foundRegrouping();

  // The search can end in something worse than the given partition when it had to change that one to
  // make it fit. Then the tree is left as it is.
  double codelength = m_hierarchy->codelength();
  double codelengthWithObjective = 0.0;
  if (isGiven && codelength >= given - minImprovement) {
    Console::detail(1, "columnar: the search did not improve the --cluster-data partition ({} vs {}); keeping the input partition", text::toPrecision(codelength), text::toPrecision(given));
    codelength = codelengthWithObjective = calcTreeCodelength();
  } else {
    if (isGiven)
      Console::detail(1, "columnar: continued from the --cluster-data partition ({}) to codelength {}", text::toPrecision(given), text::toPrecision(codelength));
    makeTree();
    codelengthWithObjective = m_search.getHierarchicalCodelength();
  }
  m_search.setHierarchicalCodelength(codelength);
  m_search.updateNumNonTrivialTopModules();

  progress.finish(fmt::format(FMT_STRING("codelength {}, {} top modules, {} levels"), text::toPrecision(codelength), m_search.numTopModules(), m_search.maxTreeDepth()));
  if (text::toPrecision(codelengthWithObjective) != text::toPrecision(codelength))
    Console::detail(1, "columnar: the output tree rescores to {} on the objective of the tree engine", text::toPrecision(codelengthWithObjective));

  if (replacesWorseThanOneModule())
    compareWithOneModule(codelength);
}

// Put the partition that the tree has (--cluster-data) on the stack, if it has any. Returns its
// codelength, or the highest number if the search is to start from the leaf nodes.
double ColumnarSearch::startFromGivenPartition()
{
  constexpr double none = std::numeric_limits<double>::max();
  // The modules of a hard partition are the leaf nodes of the search already
  if (m_search.haveHardPartition())
    return none;
  ModulePaths paths = modulePathsOf(m_search.leafNodes());
  if (!haveAnyModule(paths))
    return none;
  const bool isChanged = fitToMostCommonDepth(paths);
  if (!m_hierarchy->setPartition(paths)) {
    Console::note(0, "--cluster-data partition does not fit the columnar stack; searching from the leaf network instead.");
    return none;
  }
  if (!isChanged)
    return m_hierarchy->codelength();
  // The same for each trial
  if (m_givenCodelength < 0.0)
    m_givenCodelength = calcTreeCodelength();
  return m_givenCodelength;
}

void ColumnarSearch::optimize(bool isFlatFirst)
{
  if (m_config.twoLevel) {
    m_hierarchy->optimizeTwoLevel();
    return;
  }

  TrialOptions options;
  options.isFlatFirst = isFlatFirst;
  if (isFlatFirst)
    Console::detail(2, "columnar: flat-first trial (two-level optimum as the bottom)");
  if (replacesWorseThanOneModule()) {
    // Every other trial finds a two-level partition, which is better than what this one could end
    // in. A trial that is alone gets another chance. If it fails too, the run makes a two-level
    // search with the same seed, which can use the first pass of this one.
    const bool isAlone = m_config.numTrials == 1;
    options.worseThanOneModule = isAlone ? WorseThanOneModule::giveUpAfterSweeps : WorseThanOneModule::giveUp;
    if (isAlone)
      m_hierarchy->twoLevel().keepFirstPass();
  }
  if (m_config.fastHierarchicalSolution > 0)
    m_hierarchy->optimizeFast(options);
  else
    m_hierarchy->optimize(options);
}

// Make the tree of the partition on the stack, with the codelength of each node
void ColumnarSearch::makeTree()
{
  const ColumnarStack& stack = m_hierarchy->stack();
  {
    // initTree() tells about the tree as the initial partition of a search
    Log::ScopedMute mute;
    m_search.initTree(nodePathsOf(stack, m_search.leafNodes()));
  }
  m_stackHasTree = true;

  const auto nodes = nodesOfStack(stack, m_search.leafNodes());
  if (nodes.empty()) {
    Console::detail(2, "columnar: stack and materialized tree disagree on depth; per-level table left as initTree scored it");
    return;
  }
  StackBreakdown breakdown;
  m_hierarchy->scorer().score(stack, &breakdown);
  for (std::size_t level = 1; level < nodes.size(); ++level)
    for (std::size_t module = 0; module < nodes[level].size(); ++module)
      nodes[level][module]->codelength = breakdown.moduleTerm[level][module];
  writeIndexCodelength(breakdown.rootTerm);
}

// Whether all nodes are put in one module when that is better, as in the tree engine
bool ColumnarSearch::replacesWorseThanOneModule() const
{
  return !m_config.preferModularSolution && m_config.preferredNumberOfModules == 0;
}

// The codelength of one module is that on the stack. PartitionSearch::getOneLevelCodelength() is that
// of a tree without modules, which is another one with a correction that counts them.
void ColumnarSearch::compareWithOneModule(double codelength)
{
  if (m_oneLevelCodelength < 0.0)
    m_oneLevelCodelength = m_hierarchy->scorer().oneLevelCodelength();
  // Modules of single nodes often tie with one module but for rounding, so they only lose to it past
  // a margin. They can be worse than that, as they have no cost for meta data.
  const bool regularizedPriorOnly = m_config.regularized && !m_search.networkHasLinks();
  const double tieMargin = m_search.haveNonTrivialModules() || regularizedPriorOnly ? 0.0 : m_config.minimumCodelengthImprovement;
  if (codelength > m_oneLevelCodelength + tieMargin)
    putAllNodesInOneModule();
}

void ColumnarSearch::putAllNodesInOneModule()
{
  Console().status("Fallback", fmt::format(FMT_STRING("one module: the one-level codelength {} is shorter"), text::toPrecision(m_oneLevelCodelength)));

  InfoNode& root = m_search.root();
  InfoNode& module = root.replaceChildrenWithOneNode();
  // That removed one level, which is all there is after the two-level search. This tree can be
  // deeper, and a given partition can have its leaf nodes at different depths, so lift the nodes
  // until the module has all the leaf nodes.
  while (std::any_of(module.begin(), module.end(), [](const InfoNode& node) { return !node.isLeaf(); }))
    module.replaceChildrenWithGrandChildren();
  module.data = root.data;
  copyModuleAggregates(module, root);
  module.index = 0;
  for (InfoNode& node : module)
    node.index = 0;
  // The module has the whole codelength: with one module there is no index codebook to pay for
  module.codelength = m_oneLevelCodelength;
  root.codelength = 0.0;
  m_search.setHierarchicalCodelength(m_oneLevelCodelength);
  m_search.setIndexCodelengthOfTree(0.0);
  m_search.updateNumNonTrivialTopModules();
  m_stackHasTree = false;

  // The meta-data codelength is the one term that the run reports from the objective
  if (m_config.haveMetaData()) {
    m_search.setActiveNetworkFromLeafs();
    m_search.initPartitionFrom(std::vector<unsigned int>(m_search.numLeafNodes(), 0));
  }
}

// ===================================================
// After the trials
// ===================================================

double ColumnarSearch::searchTwoLevel(unsigned long trialSeed, double codelengthToBeat, NodePaths& tree)
{
  // The seed is drawn as in run(), for the result that --two-level gives with the same --seed
  Random random(static_cast<unsigned int>(trialSeed));
  const auto hierarchy = makeHierarchy(drawSeed(random));
  if (m_hierarchy)
    hierarchy->twoLevel().startAfter(m_hierarchy->twoLevel().firstPass());
  hierarchy->optimizeTwoLevel();
  m_regroupEscalated = m_regroupEscalated || hierarchy->twoLevel().foundRegrouping();
  if (hierarchy->codelength() < codelengthToBeat - minImprovement)
    tree = nodePathsOf(hierarchy->stack(), m_search.leafNodes());
  return hierarchy->codelength();
}

bool ColumnarSearch::repair(NodePaths& tree, double& codelength, bool freshDiscovery)
{
  // With the map equation alone the search has settled all splits and merges already
  if (!makeColumnarProblem(m_search, m_input, 0).hasAttributeCorrections())
    return false;
  const auto hierarchy = makeHierarchyOf(tree);
  if (!hierarchy)
    return false;
  hierarchy->repair(freshDiscovery);
  if (hierarchy->codelength() >= codelength - minImprovement)
    return false;
  tree = nodePathsOf(hierarchy->stack(), m_search.leafNodes());
  codelength = hierarchy->codelength();
  return true;
}

double ColumnarSearch::codelengthIfDissolved() const
{
  if (!m_hierarchy || !m_stackHasTree)
    return std::numeric_limits<double>::lowest();
  const double codelength = m_search.getHierarchicalCodelength();
  return codelength - LevelDissolution(m_hierarchy->stack(), m_hierarchy->problem()).run();
}

// This is not done in every trial, as the repair needs all leaf nodes at the same depth
bool ColumnarSearch::dissolve(NodePaths& tree, double& codelength, bool treeIsInMemory)
{
  std::unique_ptr<ColumnarHierarchy> ofTree;
  if (!treeIsInMemory || !m_hierarchy || !m_stackHasTree) {
    ofTree = makeHierarchyOf(tree);
    if (!ofTree)
      return false;
  }
  const ColumnarHierarchy& hierarchy = ofTree ? *ofTree : *m_hierarchy;
  const ColumnarStack& stack = hierarchy.stack();
  LevelDissolution dissolution(stack, hierarchy.problem());
  const double gain = dissolution.run();
  if (!dissolution.isAnyDissolved())
    return false;
  if (m_config.nonRedundant)
    return dissolveNonRedundant(nodePathsOf(stack, dissolution, m_search.leafNodes()), tree, codelength);

  StackBreakdown before;
  const double dissolved = hierarchy.scorer().score(stack, &before) - gain;
  if (dissolved >= codelength - minImprovement)
    return false;
  {
    // The tree is changed where it is, as to make it again and score it takes longer than all the rest
    Log::ScopedMute mute;
    if (!treeIsInMemory)
      m_search.initTree(tree);
    // One list of paths at a time, as they take more memory than the stack
    tree = NodePaths();
    tree = nodePathsOf(stack, dissolution, m_search.leafNodes());
    if (!liftDissolvedModules(stack, dissolution, before)) {
      m_search.initTree(tree);
      scoreNodes();
    }
  }
  codelength = dissolved;
  m_search.setHierarchicalCodelength(dissolved);
  return true;
}

// The gain is that of the standard map equation, so the tree is scored with the non-redundant one. It
// has to be made for that, so if it is not better the best tree is made again.
bool ColumnarSearch::dissolveNonRedundant(NodePaths dissolvedTree, NodePaths& tree, double& codelength)
{
  const double previousCodelength = m_search.getHierarchicalCodelength();
  m_search.initTree(dissolvedTree);
  const double dissolved = calcTreeCodelength();
  if (dissolved < codelength - minImprovement) {
    tree = std::move(dissolvedTree);
    codelength = dissolved;
    m_search.setHierarchicalCodelength(dissolved);
    return true;
  }
  m_search.initTree(tree);
  scoreNodes();
  m_search.setHierarchicalCodelength(previousCodelength);
  return false;
}

// Dissolve the modules in the tree in memory. False, and no change, if it is not the one on the
// stack.
bool ColumnarSearch::liftDissolvedModules(const ColumnarStack& stack, const LevelDissolution& dissolution, const StackBreakdown& before)
{
  const auto nodes = nodesOfStack(stack, m_search.leafNodes());
  if (nodes.empty())
    return false;
  std::vector<InfoNode*> nodeOf { &m_search.root() }; // For each node of the dissolution
  for (const auto& level : nodes)
    nodeOf.insert(nodeOf.end(), level.begin(), level.end());
  for (const int dissolved : dissolution.dissolvedNodes())
    nodeOf[static_cast<std::size_t>(dissolved)]->liftChildrenIntoParent();

  const IdVector<double> codelength = dissolution.codelengthOfNodes(stack, before);
  for (std::size_t node = 0; node < nodeOf.size(); ++node)
    if (!std::isnan(codelength[node]))
      nodeOf[node]->codelength = codelength[node];
  m_search.setIndexCodelengthOfTree(codelength[0]);
  m_search.updateNumNonTrivialTopModules();
  return true;
}

// ===================================================
// The codelength of the tree
// ===================================================

void ColumnarSearch::scoreTree() { m_search.setHierarchicalCodelength(calcTreeCodelength()); }

// calcTreeCodelength() writes them as it goes. The codelength of the tree is that of its search.
void ColumnarSearch::scoreNodes() { calcTreeCodelength(); }

// The tree is scored on a stack, where modules are added if its leaf nodes are not at the same depth.
// What those are charged is taken off again. That is exact, as a module is charged for its own flow
// and that of its children alone, and an added module has the flow of its child.
//
// It would not be for a module with both leaf nodes and modules in it. No search makes one, and one in
// --cluster-data is an error.
double ColumnarSearch::calcTreeCodelength()
{
  m_search.useIndexCodelengthOfObjective();
  ModulePaths paths = modulePathsOf(m_search.leafNodes());
  if (!haveAnyModule(paths)) {
    Console::detail(1, "columnar eval: no module structure to score on the stack, using the objective of the tree engine");
    return calcTreeCodelengthWithObjective();
  }
  const std::vector<int> numAdded = padToLongest(paths);
  const ColumnarProblem problem = makeColumnarProblem(m_search, m_input, m_config.seedToRandomNumberGenerator);
  ColumnarStack stack;
  stack.bind(problem.leaves(), problem.flow());
  stack.setFromLeafPaths(paths);
  const auto nodes = nodesOfStack(stack, m_search.leafNodes(), numAdded);
  if (nodes.empty()) {
    Console::detail(1, "columnar eval: stack and materialized tree disagree on depth; using the objective of the tree engine");
    return calcTreeCodelengthWithObjective();
  }

  StackBreakdown breakdown;
  const double codelength = StackScorer(problem, m_config.nonRedundant).score(stack, &breakdown);
  double ofAddedModules = 0.0;
  double ofTopLeafNodes = 0.0;
  for (std::size_t level = 1; level < nodes.size(); ++level) {
    for (std::size_t module = 0; module < nodes[level].size(); ++module) {
      const double charge = breakdown.moduleTerm[level][module];
      if (nodes[level][module] != nullptr)
        nodes[level][module]->codelength = charge;
      else if (level == 1)
        ofTopLeafNodes += charge;
      else
        ofAddedModules += charge;
    }
  }
  // A leaf node in the root itself is a module of one node to the non-redundant map equation, which
  // the root is charged for as there is no other node. To the standard one it is a part of the index
  // codebook, and has no codebook of its own.
  if (m_config.nonRedundant) {
    writeIndexCodelength(breakdown.rootTerm);
    m_search.root().codelength += ofTopLeafNodes;
    return codelength - ofAddedModules;
  }
  writeIndexCodelength(breakdown.rootTerm);
  return codelength - (ofAddedModules + ofTopLeafNodes);
}

// The objective has the index codelength of the standard map equation
void ColumnarSearch::writeIndexCodelength(double codelength)
{
  m_search.root().codelength = codelength;
  if (m_config.nonRedundant)
    m_search.setIndexCodelengthOfTree(codelength);
}

// With the objective of the tree engine, which is the same but for the preferred number of modules:
// there not every objective has a term for it
double ColumnarSearch::calcTreeCodelengthWithObjective()
{
  const double codelength = m_search.calcCodelengthOnTree(m_search.root(), true);
  if (m_config.preferredNumberOfModules == 0)
    return codelength;
  const unsigned int numTopModules = m_search.root().childDegree();
  const double cost = PreferredModulesCorrection::costOf(static_cast<int>(numTopModules), static_cast<int>(m_config.preferredNumberOfModules));
  m_search.root().codelength += cost;
  return codelength - m_search.calcTreeCodelengthCost(numTopModules) + cost;
}

} // namespace infomap
