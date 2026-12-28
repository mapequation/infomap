/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarSearch.h"
#include "PartitionSearch.h"
#include "SubPartition.h"
#include "../columnar/ColumnarHierarchy.h"
#include "../columnar/ColumnarMapEquation.h"
#include "../config/Config.h"
#include "../core/InfoNode.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/Random.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>

namespace infomap {

namespace {

  constexpr double minImprovement = 1e-10;

  // Give each leaf node directly under the root a module of its own, as it constitutes one.
  // Returns whether there was any.
  bool addModulesOfTopLeafNodes(std::vector<std::vector<int>>& paths)
  {
    // Past every real id, and one for each, so none of them joins another module
    int nextId = 0;
    for (const auto& path : paths)
      for (const int id : path)
        nextId = std::max(nextId, id + 1);
    bool added = false;
    for (auto& path : paths) {
      if (path.empty()) {
        path.push_back(nextId++);
        added = true;
      }
    }
    return added;
  }

  bool haveAnyModule(const std::vector<std::vector<int>>& paths)
  {
    return std::any_of(paths.begin(), paths.end(), [](const std::vector<int>& path) { return !path.empty(); });
  }

  // Make all paths equally long, as the stack has all leaf nodes on the same level, by repeating the
  // finest module of each short path. A leaf node directly under the root first gets a module of its
  // own. Returns how many levels were added for each leaf node, that module not counted.
  std::vector<int> padToUniformDepth(std::vector<std::vector<int>>& paths)
  {
    std::vector<int> padDepth(paths.size(), 0);

    // A top-level leaf can get an EMPTY path: modulePaths walks parents up
    // to but not including the root, so a leaf the root owns directly has no module in
    // its chain. initTree normalizes such a leaf into a module of its own in exactly one
    // place -- its `maxDepth == 2 || twoLevel` shortcut, which routes through
    // initPartition and gives every top-level id a real module. The empty path therefore
    // needs a file that ALSO carries a path deeper than 2 (so the shortcut does not
    // fire) and no --two-level; a file whose every path is one level deep takes the
    // shortcut, arrives here rectangular, and never had an empty path to rescue.
    //
    // Cluster input no longer produces that mix: normalizeTreePaths completes a bare
    // top-level row (`2 0.15 "A" 1`) to `2:1`, so node A arrives in a real module
    // of one node, a ragged but non-empty path. (Infomap's own writer never emitted the bare
    // row; it writes `2:1`.) Before that completion, bailing here reported the base L for an
    // L* run: twotriangles_flow.net with `1:1:1 .. 1:2:3` plus that bare row gave
    // 2.714170945 with and without --non-redundant, against a true L* of 2.187131226. The
    // rescue stays for a tree built some other way; the padding below is what every ragged
    // tree still needs.
    //
    // An empty path has no finest id to repeat, but it does not need one: a top-level
    // leaf IS a module of one node -- writing the same partition as `2:1 "A"` gives an
    // explicit module and the same L* -- so give it a synthetic module id of its own,
    // past every real id (modulePaths hands those out densely from 0) and
    // past every other synthetic one, so no two such leaves merge and none joins a real
    // module. That module is REAL for pricing (it is the module the leaf constitutes; it
    // just has no InfoNode, so writeNodeCodelengths charges it to the root, whose
    // codelength is what the per-level table already attributes to the root's direct leaf
    // children). Only the copies the repeat below stacks ABOVE it are phantom, exactly as
    // for a short non-empty path.
    addModulesOfTopLeafNodes(paths);

    if (paths.empty())
      return padDepth; // no leaves at all; the caller falls back
    const std::size_t maxDepth = std::max_element(paths.begin(), paths.end(), [](const auto& a, const auto& b) { return a.size() < b.size(); })->size();

    // Repeat each short path's own FINEST id: paths are coarsest-first and
    // seedHierarchyFromLeafPaths maps stack level j to prefix length depth-j+1, so
    // an appended duplicate becomes a single-child module ABOVE the leaf module,
    // between it and its real parent. That level costs exactly 0 under L* (the
    // parent's enter codebook is e*(plogp(e)-plogp(e))/e == 0 and the child's exit
    // term has numerator plogp(x)-0-plogp(x) == 0) and costs
    // plogp(x+e)-plogp(e)-plogp(x) under the base map equation (ninetriangles rect
    // 3.38583082 -> 3.97958082 with one such level above every leaf module, against L*
    // bit-identical at 3.078067323).
    //
    // That base cost is why this helper was once used only under --non-redundant. It no
    // longer needs to be: the charge is a per-module breakdown entry and the caller takes
    // it back off the total (padCharge), so padding now serves every objective. See
    // calcTreeCodelength for why the subtraction is exact and for the one tree
    // shape that would break it.
    for (std::size_t i = 0; i < paths.size(); ++i) {
      padDepth[i] = static_cast<int>(maxDepth - paths[i].size());
      // Copy the id out first: resize's fill value must not alias an element of the
      // vector being resized, which reallocating would leave dangling.
      const int finest = paths[i].back();
      paths[i].resize(maxDepth, finest);
    }
    return padDepth;
  }

  template <typename Function>
  auto valueOfEach(const std::vector<InfoNode*>& nodes, Function function) -> std::vector<decltype(function(*nodes.front()))>
  {
    std::vector<decltype(function(*nodes.front()))> values(nodes.size());
    std::transform(nodes.begin(), nodes.end(), values.begin(), [&](const InfoNode* node) { return function(*node); });
    return values;
  }

} // namespace

ColumnarSearch::ColumnarSearch(PartitionSearch& search, const ColumnarInput& input)
    : m_search(search), m_config(search.getConfig()), m_input(input) {}

ColumnarSearch::~ColumnarSearch() = default;

void ColumnarSearch::releaseStack() { m_stack.reset(); }

void ColumnarSearch::setUp(ColumnarHierarchy& stack, unsigned long seed)
{
  stack.search().setRun({ [this] { m_search.pollInterrupt(); }, m_config.innerParallelization, [this](unsigned int threads) { m_search.recordTeamSize(threads); } });
  if (m_search.haveHardPartition()) {
    // The leaf nodes are the modules that are kept together
    stack.buildFromLeaves(m_search.leafNodes(), m_config.isUndirectedClustering(), seed, m_config.recordsTeleportation());
  } else {
    // Lent to the stack, not copied: this is the leaf CSR, 24 B per link, and it is the same for
    // the whole run.
    stack.buildFromBorrowedLevel(m_input.leaves, ColumnarBoundaryFlow::forLeaves(m_input.leaves, m_config.isUndirectedClustering(), m_config.recordsTeleportation()), seed, 0.0);
  }
  stack.search().setRecordedTeleportation(m_config.recordsTeleportation());
  stack.setNonRedundant(m_config.nonRedundant);
  // The columnar interior refinement stops at a diminishing-returns knee; its
  // default (5e-3, set in ColumnarHierarchy) drops the low-value tail sweeps
  // (measured: on web-scale directed nets the last sweep cost ~18% of the trial
  // for +0.06% codelength; shallow nets run a single sweep and are unaffected).
  // The shared OO --tune-iteration-relative-threshold default (1e-5) is too fine
  // to trigger it, so honor that flag for the columnar engine only when the user
  // set it — explicitly on the command line (parsedOptions, so an explicit value
  // equal to the OO default also counts), or to a non-default value through the
  // library API (which bypasses the CLI parser).
  static const double kOoRelTuneDefault = Config().minimumRelativeTuneIterationImprovement;
  const bool relTuneSetExplicitly = std::any_of(m_config.parsedOptions.begin(), m_config.parsedOptions.end(), [](const ParsedOption& o) {
    return o.longName == "tune-iteration-relative-threshold";
  });
  if (relTuneSetExplicitly || m_config.minimumRelativeTuneIterationImprovement != kOoRelTuneDefault)
    stack.setMinRelativeTuneImprovement(m_config.minimumRelativeTuneIterationImprovement);
  addCorrections(stack);
}

void ColumnarSearch::addCorrections(ColumnarHierarchy& stack) const
{
  // Composable objective corrections (default none => base map equation).
  // Biased entropy-bias: same total-degree divisor as BiasedMapEquation.
  if (m_config.entropyBiasCorrection)
    stack.search().addCorrection(std::make_unique<BiasedEntropyCorrection>(m_config.entropyBiasCorrectionMultiplier, m_input.totalDegree));
  // Preferred number of modules: |K - K_pref| move-loop bias, the
  // columnar analogue of BiasedMapEquation. Objective-agnostic (composes with
  // any of the objectives below). Attached to the top-level optimizer only; its
  // sliceForLeaves is a no-op, so sub-network refines optimize without it —
  // matching OO, which does not propagate preferredNumberOfModules downward.
  if (m_config.preferredNumberOfModules != 0)
    stack.search().addCorrection(std::make_unique<PreferredModulesCorrection>(m_config.preferredNumberOfModules));
  // Metadata: one category per leaf (first dimension), flow-weighted by default
  // (unweighted uses a uniform 1/numNodes, matching MetaMapEquation).
  if (m_config.haveMetaData()) {
    const bool weightByFlow = !m_config.unweightedMetaData;
    const double unweightedFlow = m_search.leafNodes().empty() ? 1.0 : 1.0 / static_cast<double>(m_search.leafNodes().size());
    std::vector<int> leafCategory = valueOfEach(m_search.leafNodes(), [](const InfoNode& leaf) { return leaf.metaData().empty() ? 0 : static_cast<int>(leaf.metaData()[0]); });
    std::vector<double> leafWeight = valueOfEach(m_search.leafNodes(), [&](const InfoNode& leaf) { return weightByFlow ? leaf.data.flow : unweightedFlow; });
    stack.search().addCorrection(std::make_unique<MetaCorrection>(std::move(leafCategory), std::move(leafWeight), m_config.metaDataRate));
  }
  // Memory (state / higher-order): physical-node leaf-module codebook. The
  // regularized-multilayer teleport prior is not a correction: it is the flow
  // model's per-layer recorded teleportation, in the boundary rates themselves
  // (ColumnarBoundaryFlow, layered kind).
  //
  // Attached independently of the metadata correction above, not as its `else`
  // branch. They are independent codebooks over the same leaves, and the
  // distinction that makes them safe to sum is the one Config.cpp's
  // --non-redundant comment already spells out: MetaCorrection ADDS a term
  // carrying its own rate (metaDataRate, charged per unit of node-visit flow),
  // while MemCorrection SUBSTITUTES the physical-node sum plogp for the
  // state-node one INSIDE the module codebook term. Neither reads the other's
  // quantity, so composing them cannot double-count: on a small network
  // of co-located states the composed 2.247219446970401 is the memory-only
  // 1.331703102498692 plus the meta term 0.915516344471709 with a residual of
  // exactly zero in double, and the aggregation saving comes back in full
  // (-0.330578512396694 with metadata, bit-identical to the same delta without
  // it, which was 0 before this change).
  //
  // The `else` was copied from the OO dispatch in initOptimizer, where the
  // exclusivity is a type-level constraint and not a policy: MetaMapEquation and
  // MemMapEquation are sibling `final` classes with different DeltaFlowDataTypes,
  // so InfomapOptimizer<Objective> can hold exactly one. Corrections are summed
  // rather than inherited, so the columnar core has no such constraint and the
  // copy simply dropped the physical-node codebook -- --meta-data on
  // state/multilayer input scored the plain state-level map equation plus the
  // meta term. This is the one input class where -C deliberately disagrees with
  // the default engine; a composed OO objective is a separate feature.
  if (m_config.haveMemory()) {
    std::vector<int> leafPhysical = valueOfEach(m_search.leafNodes(), [](const InfoNode& leaf) { return static_cast<int>(leaf.physicalId); });
    std::vector<double> leafFlow = valueOfEach(m_search.leafNodes(), [](const InfoNode& leaf) { return leaf.data.flow; });
    stack.search().addCorrection(std::make_unique<MemCorrection>(std::move(leafPhysical), std::move(leafFlow)));
  }
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Lossy (rate-distortion): additive noise-module correction. Being additive it
  // composes with the others (unlike the OO single-inheritance objective). Reads
  // the per-leaf Markov entropy share the OO Lossy init already computed from
  // edge weights (native computation is part of the later input migration).
  if (m_config.lossy) {
    std::vector<double> lossyLeafFlow = valueOfEach(m_search.leafNodes(), [](const InfoNode& leaf) { return leaf.data.flow; });
    std::vector<double> lossyLeafEntropy = valueOfEach(m_search.leafNodes(), [](const InfoNode& leaf) { return leaf.lossyEntropy; });
    stack.search().addCorrection(std::make_unique<LossyCorrection>(std::move(lossyLeafFlow), std::move(lossyLeafEntropy), m_config.lossyLambda));
  }
#endif
}

// The tree has all leaf nodes on the same level. False if it is not a tree of these leaf nodes.
bool ColumnarSearch::seedFromTree(ColumnarHierarchy& stack, const NodePaths& tree) const
{
  const auto& leafNodes = m_search.leafNodes();
  std::unordered_map<unsigned int, std::size_t> leafOfState;
  leafOfState.reserve(leafNodes.size());
  for (std::size_t i = 0; i < leafNodes.size(); ++i)
    leafOfState.emplace(leafNodes[i]->stateId, i);

  ModulePaths paths(leafNodes.size());
  for (const auto& nodePath : tree) {
    const auto& path = nodePath.second;
    const auto leaf = leafOfState.find(nodePath.first);
    if (leaf == leafOfState.end() || path.size() < 2)
      return false;
    // The last number is that of the leaf node within its module
    paths[leaf->second].assign(path.begin(), path.end() - 1);
  }
  if (std::any_of(paths.begin(), paths.end(), [](const std::vector<int>& path) { return path.empty(); }))
    return false;
  return stack.seedHierarchyFromLeafPaths(paths);
}

// ===================================================
// Search
// ===================================================

void ColumnarSearch::run(bool flatFirst)
{
  Console::detail(1, "columnar partition (--columnar)");

  // Drawn from the generator that each trial seeds, so that trials explore different move
  // orders. The stack of the last trial is released here, so at most one is alive at a time.
  const unsigned long seed = m_search.random().randInt(0, std::numeric_limits<int>::max());
  m_stack = std::make_unique<ColumnarHierarchy>();
  m_stackHasTree = false;
  ColumnarHierarchy& stack = *m_stack;
  setUp(stack, seed);

  // Soft --cluster-data warm start: a search from the leaf network can end far above the
  // partition the user gave (a state network with -2d: the seed is 6.930934993, a search
  // from scratch gives 7.810478411).
  //
  // So continue from the seed -- the same semantics as the object-oriented
  // engine, which warm-starts from the initial partition and does not also run a
  // from-scratch search. optimizeFromSeed gates every step on the true stack
  // codelength, so its result is never worse than the SEEDED STACK; the guard after the
  // search is what extends that to the input partition itself, which a squared-up
  // ragged tree is not.
  //
  // Read off the tree here, BEFORE the search: initTree below replaces the initial
  // partition with the result.
  ModulePaths seedPaths;
  bool seeded = false;
  bool seedWasSquared = false;
  double seedOwnL = std::numeric_limits<double>::max();
  if (initialPartition(seedPaths, seedWasSquared)) {
    seeded = stack.seedHierarchyFromLeafPaths(seedPaths);
    if (!seeded)
      // Defensive: initialPartition rectangularizes, and the path count is
      // the leaf count by construction, so nothing in-tree reaches this. Say so
      // rather than discarding the seed silently, which is the bug being fixed.
      Console::note(0, "--cluster-data partition does not fit the columnar stack; searching from the leaf network instead.");
  }
  if (seeded) {
    // What the search has to beat: the INPUT partition's own codelength. Without this
    // the run can still hand back something worse than what the user supplied.
    // Where squaring left the partition intact the seeded
    // stack already holds it, so its codelength is free; where squaring coarse-grained
    // or padded the tree, the stack no longer prices the input and the tree has to be
    // scored on its own (once per run -- every trial re-materializes the same input).
    if (!seedWasSquared)
      seedOwnL = stack.hierarchicalCodelengthFromStack();
    else {
      if (m_seedCodelength < 0.0)
        m_seedCodelength = calcTreeCodelength();
      seedOwnL = m_seedCodelength;
    }
  }

  // Strategy alternation: even-numbered trials of the hierarchical
  // searches run flat-first — the two-level optimum as the bottom, hierarchy
  // grown around it — so best-of-N picks per network between the fine-blocks
  // up-build and the flat-seeded build. Meaningless for -2 (it IS the flat
  // search); the first trial keeps hierarchical-first, so -N1 is unchanged.
  // Also meaningless for a seeded trial, which does not build a bottom at all --
  // the seed IS the bottom.
  //
  // So -N1 never searches the flat basin, and that is a property of -N1, not a
  // defect: on the overlapping state family its lone trial refines a
  // wrong-basin build 1-14% above `-2 -N1` (om5 `-d -N1` 7.81 against 6.87), and
  // -N2 is where the flat-first trial supplies the flat answer. Giving the lone
  // trial the flat-first probe fixes that family but costs the healthy memory
  // networks 25-34% at -N1 for nothing; the only signal that separates the two
  // regimes is the probe's own regroup detector, and no cheaper stand-in on the
  // trial's partitions does.
  if (flatFirst && !m_config.twoLevel && !seeded) {
    Console::detail(2, "columnar: flat-first trial (two-level optimum as the bottom)");
    stack.setFlatFirstBottom(true);
  }
  // Abandon a hierarchical build that starts worse than one module,
  // exactly where the one-level fallback below applies -- the same predicate, so a
  // biased objective (preferred number of modules, prefer-modular) keeps refining --
  // and only when the run has a flat-first sibling trial to fall back on
  // (numTrials > 1: trial 2 is flat-first). The single trial of a -N1 run has no
  // sibling, and abandoning it would force the run-level rescue's two-level answer
  // even where refining the build wins (malaria -C -N1: refined 7.4920 against 7.5259
  // flat) or a hierarchy on top of it would (air30k).
  const bool fallbackApplies = !m_config.twoLevel && !seeded && !m_config.preferModularSolution && m_config.preferredNumberOfModules == 0;
  stack.setAbandonDoomedBuild(fallbackApplies && m_config.numTrials > 1);
  // The lone trial instead refines a doomed build's interior first and gives up
  // only if that leaves it above one-level: malaria / air30k recover there.
  stack.setAbandonUnrecoveredBuild(fallbackApplies && m_config.numTrials == 1);
  // The run-level rescue repeats this trial's two-level search on its seed when the
  // trial collapses; keep its pass 1 so the rescue does not sweep the leaves again
  //. One trial only: the rescue draws trial 0's seed.
  stack.search().setKeepPass1State(fallbackApplies && m_config.numTrials == 1);

  // With -2 (--two-level): the two-level search only, no hierarchy build.
  // With -F (--fast-hierarchical-solution, reused here as the columnar fast
  // switch): the lighter "flexible" search (up-build + one bottom re-partition
  // within grandparents), skipping the full interior-layer refinement. Without
  // either, the default converge search (screen up-build strategies, then refine
  // the winner to the diminishing-returns knee).
  // The trial's one status line: live while the search runs, then frozen into its
  // result -- the counterpart of the object-oriented engine's "Two-level" line.
  auto progress = Console().progress("Columnar");
  progress.update("working…");
  double codelength = seeded
      ? stack.optimizeFromSeed(m_config.twoLevel, m_config.tuneIterationLimit)
      : m_config.twoLevel
      ? stack.optimizeTwoLevelStack()
      : m_config.fastHierarchicalSolution > 0
      ? stack.optimizeFlexible(1, m_config.tuneIterationLimit)
      : stack.optimizeColumnar(1, m_config.tuneIterationLimit);
  // Nothing the seeded search produced beats the input partition: hand the input back
  // unchanged rather than a worse partition. It is already the tree in memory (the
  // search works on the columnar stack and only initTree below replaces the tree), so
  // "keeping" it means not materializing the search's result -- and that also keeps a
  // ragged input tree exactly as given, which the stack could not have represented.
  // Re-scoring it stamps this trial's InfoNode charges the same way a materialized
  // result gets them.
  m_regroupEscalated = stack.search().regroupEscalated();

  const bool keepSeed = seeded && codelength >= seedOwnL - 1e-10;
  if (keepSeed) {
    Console::detail(1, "columnar: the search did not improve the --cluster-data partition ({} vs {}); keeping the input partition", text::toPrecision(codelength), text::toPrecision(seedOwnL));
    codelength = calcTreeCodelength();
  } else if (seeded)
    Console::detail(1, "columnar: continued from the --cluster-data partition ({}) to codelength {}", text::toPrecision(seedOwnL), text::toPrecision(codelength));

  // The codelength of the stack is the one that the search made shorter. The objective scores the
  // tree in initTree(), and can disagree: it does not have all terms that the engine adds.
  double codelengthWithObjective = codelength;
  if (!keepSeed) {
    makeTree(stack);
    codelengthWithObjective = m_search.getHierarchicalCodelength();
  }
  m_search.setHierarchicalCodelength(codelength);
  m_search.updateNumNonTrivialTopModules();

  progress.finish(fmt::format(FMT_STRING("codelength {}, {} top modules, {} levels"), text::toPrecision(codelength), m_search.numTopModules(), m_search.maxTreeDepth()));
  // Shown only where it differs at printed precision
  if (text::toPrecision(codelengthWithObjective) != text::toPrecision(codelength))
    Console::detail(1, "columnar: the output tree rescores to {} on the object-oriented objective", text::toPrecision(codelengthWithObjective));

  // One-level fallback: the search can end in modules that are worse than one module, for
  // example on near-random networks. TwoLevelSearch::isWorseThanOneModule() is the same rule.
  //
  // The comparison is with the codelength of one module on the stack, not with
  // PartitionSearch::getOneLevelCodelength(), which is that of a tree without modules. Under
  // --entropy-corrected they differ by multiplier/(2*totalDegree) (ninetriangles 4.918622452 vs
  // 4.925032709), and the non-redundant code has no other price for it.
  if (!m_config.preferModularSolution && m_config.preferredNumberOfModules == 0) {
    // Once for each instance and not for each trial: it cost malaria -N10 a measurable +1.3 %
    if (m_oneLevelCodelength < 0.0)
      m_oneLevelCodelength = stack.oneLevelCodelength();
    // Modules of single nodes often tie with one module up to rounding, so they only lose
    // to it past a margin. They can lose by more: they score 0 on the meta-data term.
    const bool regularizedPriorOnly = m_config.regularized && !m_search.networkHasLinks();
    const double tieMargin = m_search.haveNonTrivialModules() || regularizedPriorOnly ? 0.0 : m_config.minimumCodelengthImprovement;
    if (codelength > m_oneLevelCodelength + tieMargin)
      putAllNodesInOneModule();
  }
}

// Make the tree of the partition on the stack, with the codelength of each node
void ColumnarSearch::makeTree(const ColumnarHierarchy& stack)
{
  {
    // initTree() tells about the tree as the initial partition of a search
    Log::ScopedMute mute;
    m_search.initTree(stack.toNodePaths(m_search.leafNodes()));
  }
  m_stackHasTree = true;

  // The per-level table and modules[].codelength of the JSON output read the codelength of the
  // nodes, and initTree() scores them with the objective, or not at all if the tree is flat.
  columnar::StackBreakdown breakdown;
  stack.codelengthBreakdownFromStack(breakdown);
  double padCharge = 0.0;
  if (!writeNodeCodelengths(stack, breakdown, {}, padCharge))
    Console::detail(2, "columnar: stack and materialized tree disagree on depth; per-level table left as initTree scored it");
  else if (m_config.nonRedundant)
    m_search.setIndexCodelengthOfTree(breakdown.rootTerm);
}

void ColumnarSearch::putAllNodesInOneModule()
{
  Console().status("Fallback", fmt::format(FMT_STRING("one module: the one-level codelength {} is shorter"), text::toPrecision(m_oneLevelCodelength)));

  InfoNode& root = m_search.root();
  InfoNode& module = root.replaceChildrenWithOneNode();
  // That removed one level, which is all there is after the two-level search. This tree can be
  // deeper, so lift the nodes until the module has the leaf nodes.
  while (module.firstChild() != nullptr && !module.firstChild()->isLeaf())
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

// The modules of each leaf node in the partition that the tree starts with (--cluster-data).
// False if there is none, or if the leaf nodes are its modules. squared tells if the stack does not
// hold it as it was given, as it has all leaf nodes on the same level.
bool ColumnarSearch::initialPartition(ModulePaths& paths, bool& squared) const
{
  paths.clear();
  squared = false;
  // A hard --cluster-data partition is already collapsed into the leaf network the
  // search optimizes (see setUp), so there is nothing to seed.
  if (m_search.leafNodes().empty() || m_search.haveHardPartition())
    return false;

  paths = modulePaths();
  // Read off the paths and not from haveModules(), which looks at the first child of the root only:
  // the start would depend on the order of the rows in the cluster file.
  if (!haveAnyModule(paths)) {
    paths.clear();
    return false;
  }

  // The partition is unchanged by it, but whether the stack then prices the tree the same way
  // depends on where the root's direct leaf children are charged. Paying one tree score per run
  // is cheaper than being wrong about that.
  squared = addModulesOfTopLeafNodes(paths);

  // The strict-level stack holds one module level per leaf, so a ragged tree has to be
  // squared up. Truncate to the MODE depth: a deeper path loses its finest levels,
  // which is a clean coarse-graining of that subtree, and a shallower one repeats its
  // own finest id, a single-child pass-through above its leaf module.
  //
  // Measured against the two alternatives -- padding every short path up to the
  // deepest, and dropping to the finest level alone -- on the ragged trees in the
  // benchmark set, each network seeded with its own object-oriented tree
  // (`-C --seed 123 -N1 -c <tree>`):
  //
  //   tree seed (depths)     mode (this)      pad to max     finest only
  //   powergrid (4-7)         4.74974076     4.752217852    4.751400221   <- mode wins
  //   science2001 (2-4)      7.831943521     7.835336866    7.832740037   <- mode wins
  //   air30k (2-4)           5.393962436     5.393962436    5.393962436
  //   netsci (2-5)           4.043438853     4.043438853    4.043438853
  //   web-NotreDame (3-12)   5.566025331     5.566025331    5.566025331
  //
  // Mode wins the two it can win and ties the three the guard below decides (there the
  // search does not beat the tree, so the tree comes back unchanged whatever the
  // squaring did), and it is the cheapest of the three -- web-NotreDame 4.4s against
  // 11.2s for padding and 5.8s for the finest level, both of which hand the up-build a
  // far finer bottom to work from.
  //
  // Ties go to the shallower depth (the map below iterates ascending): padding is the
  // lossy direction under the base map equation, which charges
  // plogp(x+e)-plogp(e)-plogp(x) per node for a pass-through level.
  std::map<std::size_t, std::size_t> leavesAtDepth;
  for (const auto& path : paths)
    ++leavesAtDepth[path.size()];
  std::size_t depth = 0;
  std::size_t mostLeaves = 0;
  for (const auto& it : leavesAtDepth)
    if (it.second > mostLeaves) {
      mostLeaves = it.second;
      depth = it.first;
    }
  if (depth == 0)
    return false; // no leaves at all
  if (leavesAtDepth.size() > 1)
    squared = true;

  for (auto& path : paths) {
    // Copy the id out first: resize's fill value must not alias an element of the
    // vector being resized, which reallocating would leave dangling.
    const int finest = path.back();
    path.resize(depth, finest);
  }
  return true;
}

// ===================================================
// After the trials
// ===================================================

double ColumnarSearch::searchTwoLevel(unsigned long trialSeed, double codelengthToBeat, NodePaths& tree)
{
  ColumnarHierarchy stack;
  // The seed drawn as run() draws it, for the result that --two-level gives with the same --seed
  Random random(static_cast<unsigned int>(trialSeed));
  setUp(stack, random.randInt(0, std::numeric_limits<int>::max()));
  // With one trial, its pass 1 is the pass 1 of this search (same seed, same leaves), so start from
  // it rather than sweep again. A stack with another seed is ignored.
  if (m_stack)
    stack.search().adoptPass1State(m_stack->search());
  const double codelength = stack.optimizeTwoLevelStack();
  // Whether or not the result is kept: when it only ties with one module, the repair's extraction
  // from that module is what --two-level runs with the same seed.
  m_regroupEscalated = m_regroupEscalated || stack.search().regroupEscalated();
  if (codelength < codelengthToBeat - minImprovement)
    tree = stack.toNodePaths(m_search.leafNodes());
  return codelength;
}

namespace {

  // Of the searches after the trials: decoupled from the seed of every trial
  unsigned long seedAfterTrials(const Config& config) { return config.seedToRandomNumberGenerator + 0x9e3779b9UL; }

  bool isTwoLevel(const NodePaths& tree)
  {
    return std::all_of(tree.begin(), tree.end(), [](const NodePaths::value_type& nodePath) { return nodePath.second.size() == 2; });
  }

} // namespace

bool ColumnarSearch::repair(NodePaths& tree, double& codelength, bool freshDiscovery)
{
  ColumnarHierarchy stack;
  setUp(stack, seedAfterTrials(m_config));
  // Base objective: the two-level split operator is a no-op, and the
  // hierarchical one is measurably not worth its scaffolding — on the base
  // networks the whole once-per-run pass buys −0.0005% (web-NotreDame) and
  // −0.0008% (science2001) while re-building a 325k-node optimizer, seeding a
  // 6-level stack and re-materializing the tree (+7.0% and +0.3% CPU). The
  // repairable hierarchical headroom lives on the memory/state objectives.
  if (!stack.search().hasAttributeCorrections())
    return false;
  // Single-trial runs pay the expensive fresh split discovery only when the
  // trial's own regroup detector escalated (the pathology signal): on a
  // healthy network the fresh sub-clusters are where the -N1 repair's whole
  // cost lives (malaria -C -N1: 0.36 -> 0.96 s) while the cheap sources are
  // what it would have used anyway. -N >= 2 always runs in full, as before.
  stack.setFreshDiscovery(freshDiscovery);

  if (!seedFromTree(stack, tree))
    return false;
  // A tree of several levels is repaired by the hierarchical split operator (COL_HSPLIT_WINNER),
  // and a flat one by the two-level interleave
  const double repaired = isTwoLevel(tree) ? stack.deepRepairTwoLevelStack() : stack.deepRepairHierarchicalStack();
  if (repaired >= codelength - minImprovement)
    return false;
  tree = stack.toNodePaths(m_search.leafNodes());
  codelength = repaired;
  return true;
}

double ColumnarSearch::codelengthIfDissolved() const
{
  if (!m_stack || !m_stackHasTree)
    return std::numeric_limits<double>::lowest();
  return m_search.getHierarchicalCodelength() + m_stack->dissolveUnprofitableLevels(true);
}

bool ColumnarSearch::dissolve(NodePaths& tree, double& codelength, bool treeIsInMemory)
{
  // Not in every trial: repair() needs all leaf nodes on the same level, so this would forfeit
  // what it gains on the memory and state objectives.
  //
  // With one trial nothing is built: the stack of the trial has the tree.
  std::unique_ptr<ColumnarHierarchy> seeded;
  if (!treeIsInMemory || !m_stack || !m_stackHasTree) {
    seeded = std::make_unique<ColumnarHierarchy>();
    setUp(*seeded, seedAfterTrials(m_config));
    if (!seedFromTree(*seeded, tree))
      return false;
  }
  ColumnarHierarchy& stack = seeded ? *seeded : *m_stack;

  const double dissolved = stack.dissolveUnprofitableLevels();
  if (!stack.hasDissolvedResult())
    return false;
  if (m_config.nonRedundant)
    return dissolveNonRedundant(stack, tree, codelength);

  // The pass prices the base module-of-modules terms plus the entropy bias's
  // free-parameter count, which is every term a dissolve can move under every
  // objective but L* (the other corrections are functions of the leaf modules,
  // which it never touches; see ColumnarCorrection::dissolveGainPerInternalNode).
  // So its own accounting IS the ragged tree's codelength -- the round-trip test in
  // test_partition.cpp re-scores the written tree and gets the same number -- and
  // the decision needs neither a materialization nor a second stack build. A
  // rejected proposal costs the pass alone and never touches the tree.
  if (dissolved >= codelength - minImprovement) {
    stack.clearDissolvedPaths();
    return false;
  }
  // Lift the children of each dissolved module into its parent, and write the codelengths of the
  // pass on the nodes that are kept. To make the tree again and score it took ~70 % of the pass on
  // web-NotreDame -d -N1 (0.43 of 0.6 s).
  NodePaths dissolvedTree = stack.toNodePaths(m_search.leafNodes());
  {
    Log::ScopedMute mute;
    if (!treeIsInMemory)
      m_search.initTree(tree);
    if (!liftDissolvedModules(stack)) {
      // Not known to happen: the tree in memory is not the one on the stack
      m_search.initTree(dissolvedTree);
      scoreNodes();
    }
  }
  stack.clearDissolvedPaths();
  tree = std::move(dissolvedTree);
  codelength = dissolved;
  m_search.setHierarchicalCodelength(dissolved);
  return true;
}

// The pass prices the modules with the base map equation, so score the tree it proposes with the
// non-redundant code, and keep it only if it is shorter. To score it is to make it, so if it is not
// kept, the best tree is made again.
bool ColumnarSearch::dissolveNonRedundant(ColumnarHierarchy& stack, NodePaths& tree, double& codelength)
{
  const double previousCodelength = m_search.getHierarchicalCodelength();
  NodePaths dissolvedTree = stack.toNodePaths(m_search.leafNodes());
  stack.clearDissolvedPaths();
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
bool ColumnarSearch::liftDissolvedModules(const ColumnarHierarchy& stack)
{
  // The tree in memory is the rectangular winner the stack holds, so every leaf's
  // ancestor chain is its module chain in the stack and the two can be walked side by
  // side to name each stack module's InfoNode. Pointer identity, not module ids:
  // initTree is free to renumber. Validated in full before anything moves.
  const int top = stack.stack().topLevel();
  if (top < 2 || m_search.leafNodes().empty() || stack.dissolveNumNodes() == 0)
    return false;
  std::vector<InfoNode*> nodeOf(static_cast<std::size_t>(stack.dissolveNumNodes()), nullptr);
  for (std::size_t i = 0; i < m_search.leafNodes().size(); ++i) {
    InfoNode* node = m_search.leafNodes()[i]->parent();
    int module = stack.stack().leafModule(static_cast<int>(i));
    for (int k = 1; k <= top; ++k) {
      if (node == nullptr || node->isRoot())
        return false; // the tree is shallower than the stack here
      InfoNode*& slot = nodeOf[static_cast<std::size_t>(stack.dissolveNodeId(k, module))];
      if (slot != nullptr && slot != node)
        return false; // two leaves disagree on a module's node
      slot = node;
      node = node->parent();
      if (k < top)
        module = stack.stack().parent(k, module);
    }
    if (node == nullptr || !node->isRoot())
      return false; // the tree is deeper than the stack here
  }
  for (int id : stack.dissolvedOrder())
    if (nodeOf[static_cast<std::size_t>(id)] == nullptr)
      return false;

  // Replay the dissolves in the pass's order: each lifts a module's children into its
  // then-current parent, which is where the pass had them too.
  for (int id : stack.dissolvedOrder()) {
    InfoNode*& node = nodeOf[static_cast<std::size_t>(id)];
    node->liftChildrenIntoParent();
    node = nullptr;
  }
  // Stamp the kept nodes: their codelength on the dissolved tree, every correction's
  // share included, so the per-level table and the file agree with the headline.
  const std::vector<double>& terms = stack.dissolvedNodeTerms();
  for (std::size_t id = 1; id < terms.size(); ++id)
    if (nodeOf[id] != nullptr && !std::isnan(terms[id]))
      nodeOf[id]->codelength = terms[id];
  m_search.root().codelength = terms[0];
  // The objective has the index codelength of the tree before
  m_search.setIndexCodelengthOfTree(terms[0]);
  m_search.updateNumNonTrivialTopModules();
  return true;
}

// ===================================================
// The codelength of the tree
// ===================================================

void ColumnarSearch::scoreTree() { m_search.setHierarchicalCodelength(calcTreeCodelength()); }

// calcTreeCodelength() writes them as it goes. The codelength of the tree is that of its search.
void ColumnarSearch::scoreNodes() { calcTreeCodelength(); }

ColumnarSearch::ModulePaths ColumnarSearch::modulePaths() const
{
  // For each leaf, walk parents up to (not including) the root, collecting the
  // enclosing modules finest-first, then reverse to coarsest-first. Distinct
  // module nodes get distinct ids (by pointer identity) so seedHierarchyFromLeafPaths
  // can hash path prefixes into per-level module ids.
  ModulePaths paths(m_search.leafNodes().size());
  std::unordered_map<const InfoNode*, int> moduleId;
  moduleId.reserve(m_search.leafNodes().size());
  for (std::size_t i = 0; i < m_search.leafNodes().size(); ++i) {
    std::vector<int> chain; // finest-first
    for (const InfoNode* m = m_search.leafNodes()[i]->parent(); m != nullptr && m != &m_search.root(); m = m->parent()) {
      auto res = moduleId.emplace(m, static_cast<int>(moduleId.size()));
      chain.push_back(res.first->second);
    }
    std::reverse(chain.begin(), chain.end()); // coarsest-first (top .. finest)
    paths[i] = std::move(chain);
  }
  return paths;
}

double ColumnarSearch::calcTreeCodelengthWithObjective()
{
  // calcCodelengthOnTree dispatches through m_optimizer, so it reproduces every
  // correction that HAS an object-oriented counterpart (checked to agree with the
  // columnar engine on a rectangular tree for base, -d, -d --recorded-teleportation,
  // --markov-time, --variable-markov-time, --entropy-corrected, --meta-data and
  // --regularized). It also writes InfoNode::codelength on every module, so both the
  // total and the decomposition come from this one objective.
  const double L = m_search.calcCodelengthOnTree(m_search.root(), true);
  if (m_config.preferredNumberOfModules == 0)
    return L;
  // --preferred-number-of-modules: both engines count K as the TOP modules
  // (calcTreeCodelengthCost is handed the root's child degree, and
  // PreferredModulesCorrection::hierarchicalCorrection charges the stack's top
  // level). But only the biased map equation carries the term: the
  // memory, meta-data and lossy objectives return 0 from calcTreeCodelengthCost,
  // while the columnar stack composes the bias with every objective. Swap the
  // object-oriented term for the columnar one, so the tree this fallback scores is
  // priced as the stack would price it. It has no per-module home, so it goes on
  // the root -- the convention PreferredModulesCorrection uses when it does have a
  // stack to charge.
  const unsigned int numTopModules = m_search.root().childDegree();
  const double penalty = PreferredModulesCorrection::costOf(static_cast<int>(numTopModules), m_config.preferredNumberOfModules);
  m_search.root().codelength += penalty;
  return L - m_search.calcTreeCodelengthCost(numTopModules) + penalty;
}

double ColumnarSearch::calcTreeCodelength()
{
  m_search.useIndexCodelengthOfObjective();
  ColumnarHierarchy stack;
  // Through setUp, not a bare buildFromLeaves: it BORROWS the leaf
  // CSR the run already built where that is eligible, instead of walking the InfoNode
  // leaf tree again. Scoring does not care which, but rewriteNodeCodelengths calls
  // this once per run on the restore path, where rebuilding a 325k-node/1.5M-link leaf
  // level is the whole difference. Measured on the restore PHASE itself (--timing-json
  // best_restore_s, web-NotreDame -d -C -N10 --seed 123, 5 interleaved reps per arm,
  // min/median): 0.299/0.304 s without this re-score, 0.498/0.511 s with it and the
  // borrow, 0.582/0.592 s with it and a bare buildFromLeaves. So the re-score costs
  // ~0.20 s and the borrow takes ~0.084 s off that -- about 30% of it, not half.
  // Against the quietest whole run in that session (18.25 s CPU) the re-score is
  // ~+1.1% with the borrow and ~+1.6% without. The phase timer is quoted rather than a
  // whole-run A/B because a whole-run A/B on a loaded machine cannot see a 1% effect:
  // 7 interleaved reps in the same session put the three arms' minima at 19.69 / 19.93
  // / 19.78 s with the medians in a different order again.
  setUp(stack, m_config.seedToRandomNumberGenerator);
  auto paths = modulePaths();
  // A ragged tree does not fit the strict-level stack, and the object-oriented fallback
  // below cannot price the non-redundant code at all (no OO non-redundant objective
  // exists; the whole implementation is in Columnar*), so it silently reported base L
  // for --non-redundant runs -- ninetriangles ragged 3.458078031 for both objectives,
  // against the true non-redundant value. Under --non-redundant the tree can be made
  // rectangular for free instead; see padToUniformDepth.
  // Rectangularize whenever the tree HAS a module structure. A pass-through level is free
  // under --non-redundant and costs real bits under the base map equation, but the stamping
  // below takes the phantom levels' charge back off the total in full (padCharge), so the
  // tree is priced exactly for every objective.
  //
  // Why the subtraction is exact, for every objective: a phantom p inserted between a
  // module x and its real parent P is an exact copy of x's flow / enter / exit / teleport
  // aggregates (ColumnarBoundaryFlow::aggregate over a singleton assignment), and every per-module term in
  // the scorer reads only that module's own exit and its children's enter -- never a
  // depth, a level count or a grandparent. So P's term is unchanged (its child p
  // contributes the same enter x did), x's term is unchanged, and p's whole cost is its
  // own breakdown entry: for the base objective plogp(a+b)-plogp(a)-plogp(b), which is
  // exactly 2a on undirected input. Because the duplicate is APPENDED and paths are
  // coarsest-first, x keeps the level-1 leaf-codebook role; prepending it would re-price x
  // as a module-of-modules and the cancellation would fail.
  //
  // PRECONDITION, enforced elsewhere: no module has both a leaf child and a sub-module
  // child. Under that shape the padding is not a pass-through insertion -- P's direct leaf
  // children would be grouped into a genuinely new module and the stamping would mark the
  // REAL module P as phantom and subtract its term. validateClusterDataTreeShape rejects
  // such input and the search never builds it, which is what makes this safe.
  //
  // A tree with NO modules at all is a different matter and is excluded here: every leaf
  // path is empty, so padding would hand each leaf a synthetic module of its own and score
  // a SINGLETON partition instead of the module-less one asked about. That is not this
  // function's question to answer, so it drops through to the fallback below.
  //
  // The test is "does SOME leaf have a module", read off the paths, and deliberately not
  // haveModules(): that predicate looks at m_root.firstChild() alone, so it answers false for a
  // tree whose first child happens to be a bare top-level leaf even though the rest of the
  // tree is fully modular. Gating on it made the result depend on the ORDER of the rows in
  // the cluster file -- moving the bare leaf to the top of
  // twotriangles_top_level_leaf.tree took L* from 2.187131226 to 3.02401125, the base L,
  // because the fallback below reports an objective the object-oriented side cannot express.
  const std::vector<int> padDepth = haveAnyModule(paths) ? padToUniformDepth(paths) : std::vector<int>();
  if (!stack.seedHierarchyFromLeafPaths(paths)) {
    // Only one shape reaches this now: a tree with no module structure at all, whose leaf
    // paths are all empty and which the padding above deliberately leaves alone. There is
    // no partition for the stack to hold, so the module-less codelength is what the
    // object-oriented scorer is still asked for. Every ragged tree that DOES carry a
    // partition is now scored on the columnar stack.
    Console::detail(1, "columnar eval: no module structure to score on the stack, using object-oriented codelength");
    return calcTreeCodelengthWithObjective();
  }
  columnar::StackBreakdown breakdown;
  const double L = stack.codelengthBreakdownFromStack(breakdown);
  double padCharge = 0.0;
  if (!writeNodeCodelengths(stack, breakdown, padDepth, padCharge)) {
    // The helper has already put the whole tree back on the object-oriented
    // objective, so report that objective's total as well. Returning the columnar L
    // here would pair a total that still carries the phantom levels' charge with
    // base-L per-node values -- two objectives in the one branch that exists to keep
    // them together. Defensive: nothing in-tree reaches it.
    Console::detail(1, "columnar eval: stack and materialized tree disagree on depth; using object-oriented codelength");
    return calcTreeCodelengthWithObjective();
  }
  if (m_config.nonRedundant)
    m_search.setIndexCodelengthOfTree(breakdown.rootTerm);
  return L - padCharge;
}

bool ColumnarSearch::writeNodeCodelengths(const ColumnarHierarchy& stack,
                                          const columnar::StackBreakdown& breakdown,
                                          const std::vector<int>& padDepth,
                                          double& padCharge)
{
  padCharge = 0.0;
  const int topLevel = stack.stack().topLevel();
  if (topLevel < 1 || m_search.leafNodes().empty())
    return false;

  // Walk each leaf's ancestor chain in the tree next to its module chain in the
  // stack. Pointer identity, not the module ids in toNodePaths: initTree is free
  // to renumber, and the same walk then serves a tree materialized from a cluster
  // file, where no columnar id ever existed.
  //
  // The two chains have the same length unless the paths were padded, in which
  // case the leaf's finest module owns the padDepth phantom levels below its real
  // one. Those have no InfoNode: under L* the scorer charges them exactly 0 (that
  // is the theorem the padding rests on), so the only thing that can land on them
  // is a correction that counts nodes -- --entropy-corrected charges each one
  // multiplier/(2*totalDegree). Collect that as padCharge for the caller to take
  // off the reported total, which is the analytic discount
  // padNodes*multiplier/(2*totalDegree) without this code naming a correction.
  //
  // One stack module has no InfoNode and is NOT phantom: the synthetic bottom module
  // padToUniformDepth gives a top-level leaf, whose parent is the root. It is
  // the module that leaf constitutes, so its charge belongs in the reported total --
  // put it on the root, which is the node perLevelCodelength already charges
  // for the root's direct leaf children, so the per-level table still totals the
  // codelength.
  const bool anyPad = std::any_of(padDepth.begin(), padDepth.end(), [](int d) { return d > 0; });
  double rootLeafCharge = 0.0;
  std::vector<int> chain;
  std::vector<InfoNode*> ancestors;
  std::vector<std::vector<char>> isPad(anyPad ? static_cast<std::size_t>(topLevel) + 1 : 0);
  for (int k = 1; anyPad && k <= topLevel; ++k)
    isPad[static_cast<std::size_t>(k)].assign(breakdown.moduleTerm[static_cast<std::size_t>(k)].size(), 0);

  for (std::size_t i = 0; i < m_search.leafNodes().size(); ++i) {
    chain.clear();
    for (int m = stack.stack().leafModule(static_cast<int>(i)), k = 1;; ++k) {
      chain.push_back(m);
      if (k == topLevel)
        break;
      m = stack.stack().parent(k, m);
    }
    ancestors.clear();
    for (InfoNode* p = m_search.leafNodes()[i]->parent(); p != nullptr && p != &m_search.root(); p = p->parent())
      ancestors.push_back(p);
    const int pad = padDepth.empty() ? 0 : padDepth[i];
    // A top-level leaf has no ancestor below the root, so its stack chain is one
    // module longer than its tree chain: the synthetic bottom module. (Only the
    // padding produces such a leaf here -- a stack seeded from toNodePaths always
    // gives every leaf a module, and an unpadded empty path makes
    // seedHierarchyFromLeafPaths fail before this.)
    const bool syntheticBottom = ancestors.empty();
    if (static_cast<int>(ancestors.size()) + (syntheticBottom ? 1 : 0) + pad != topLevel) {
      // Defensive only -- initTree materializes exactly the stack it was handed, and
      // a seeded stack has exactly the tree's depth. Earlier leaves may already carry
      // stack charges, so put the whole tree back on one objective (the base one, the
      // only one calcCodelengthOnTree can express) rather than leaving it half and half.
      m_search.calcCodelengthOnTree(m_search.root(), true);
      return false;
    }
    // The padded copies sit ABOVE the leaf's finest module: stack level 1 is the
    // module whose children are the leaves -- real, or the synthetic one a top-level
    // leaf constitutes -- and levels 2..pad+1 are the single-child pass-throughs
    // between it and its real parent.
    for (int k = 1; anyPad && k <= pad; ++k)
      isPad[static_cast<std::size_t>(k + 1)][static_cast<std::size_t>(chain[static_cast<std::size_t>(k)])] = 1;
    if (syntheticBottom)
      rootLeafCharge += breakdown.moduleTerm[1][static_cast<std::size_t>(chain[0])];
    for (std::size_t a = 0; a < ancestors.size(); ++a) {
      const std::size_t level = a == 0 ? 1 : a + static_cast<std::size_t>(pad) + 1;
      ancestors[a]->codelength = breakdown.moduleTerm[level][static_cast<std::size_t>(chain[level - 1])];
    }
  }

  for (int k = 1; anyPad && k <= topLevel; ++k)
    for (std::size_t m = 0; m < isPad[static_cast<std::size_t>(k)].size(); ++m)
      if (isPad[static_cast<std::size_t>(k)][m] != 0)
        padCharge += breakdown.moduleTerm[static_cast<std::size_t>(k)][m];

  // The synthetic module a bare top-level leaf was given is where the two objectives
  // genuinely disagree about what the FILE MEANS, so it is charged per objective rather
  // than uniformly.
  //
  // Under L* the three spellings of that partition -- bare `2 "A"`, explicit `2:1 "A"`,
  // and `2:1:1 "A"` -- are one partition and must score alike, which is what keeping this
  // charge in the total achieves (it is not zero: dropping it moves the bare spelling from
  // 2.187131226 to 2.037131226 on twotriangles_flow, breaking the equality the L* tests
  // pin). Under the base map equation a bare top-level leaf is addressed in the ROOT's own
  // codebook and gets no module codebook of its own -- bare 2.714170945 against explicit
  // 3.014170945, pinned with the note that base "must not move" -- so there the synthetic
  // module's charge is one the tree does not contain, and it comes off.
  //
  // Both readings predate this function being able to score a ragged tree natively; the
  // inconsistency between them is a modelling question, not something to settle here. What
  // matters is that neither value moves now that the object-oriented scorer is out of the
  // path.
  if (!m_config.nonRedundant)
    padCharge += rootLeafCharge;
  m_search.root().codelength = breakdown.rootTerm + (m_config.nonRedundant ? rootLeafCharge : 0.0);
  return true;
}

} // namespace infomap
