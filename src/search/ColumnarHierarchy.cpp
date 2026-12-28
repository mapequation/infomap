/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

// The stacked-hierarchy search of the columnar engine: the operators that change
// the stack and the drivers that sequence them. The move loop and the two-level
// search they call live in ColumnarTwoLevel.cpp.

#include "ColumnarHierarchy.h"
#include "../core/ColumnarTeleportSums.h"
#include "../core/ColumnarIds.h"
#include "../core/InfoNode.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <unordered_map>
#include <utility>

namespace infomap {

namespace {
  // splitmix64's finalizer: spreads a sum of hashes before it is summed again.
  inline std::uint64_t mixHash(std::uint64_t x)
  {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
  }
} // namespace

using namespace columnar;

namespace {

  // Flat-first trials: the cheap flat probe (full aggregation, no leaf
  // fine-tune) must land within this relative margin of the fine-blocks
  // up-build's post-build codelength for the trial to complete the expensive
  // leaf-level flat pipeline. Measured across the benchmark set, every network
  // where the flat search truly wins probes at est/build <= 1.000 (air30k
  // 0.84, malaria 0.88, jazz 0.996, lazega 0.995) and every true flat-loser
  // probes at >= 1.008 (science2001 1.008, netsci 1.034, powergrid 1.10,
  // web-NotreDame 1.18) — the post-build refinement gains more than the flat
  // completion does, so a generous margin only buys false positives. 0.5%
  // sits in the middle of the observed gap.
  constexpr double kFlatProbeMargin = 0.005;

  // Deep repair's fresh split discovery (splitTopModules). A module
  // holding at least this share of the leaves, next to other modules, is not
  // sub-clustered from singletons: the search converged to it, and that
  // sub-problem is the whole-network search again. Measured: the regularized
  // om5-om8 E100000 winners hold one module of 98.6-99.1% (each re-derivation
  // 0.4 s for <= 0.02% in bits); the largest module on every other benchmark
  // winner holds at most 31%. Decided on the repair's seed, so the one-level
  // fallback (a single module, which no search produced) is repaired in full.
  constexpr double kWholeNetworkModuleShare = 0.95;

  // ...and a fresh derivation is repeated only while the last one bought at least
  // this fraction of the codelength per whole network of leaves it re-clustered
  // (the work a derivation pays, cache misses only). The productive rounds sit
  // far above it (malaria 0.04-0.5%, om2 >= 0.019%, om4 4.6%); the om5 regularized
  // re-draws of a barely changed module at 0.0003%. Near the threshold a round
  // buys <= 0.01% either way, so its sensitivity is in seconds, not bits.
  constexpr double kFreshYieldPerNetwork = 1e-4;

  // The same bar when the repair's seed is one module (the one-level fallback), where
  // the derivations stop at pass-1 blocks: each is cheap and the rounds after the
  // first buy 0.005-0.03%, so 1e-4 lets them run 4-7 times.
  constexpr double kFreshYieldOneModule = 5e-4;

  // The share of a grandparent's units that a re-refine gets back as singletons
  // (buildPartialSeed). 1 would search from singletons, and 0 would only reproduce the
  // partition. The codelength is flat between 0.25 and 0.5 and gets worse above 0.6,
  // where too little is locked.
  constexpr double kPartialSeedRelease = 0.40;

  // A round of the winner's repair (split, leaf re-tune, merge) that improves the
  // codelength by less than this fraction is a stall: the repair's last round, or
  // its last before the corrections' targets are offered (deepRepairTwoLevelStack).
  // On the dense network of 400 journals the rounds after the last productive one
  // gain 1e-7 to 4e-6 of the codelength each and are a third of the instructions
  // of a `--regularized -N1` run (178.7G -> 122.2G, for +0.0003% in bits). At 1e-4
  // the repair of om2_N256_E50k `-2d --regularized` and om8_N256_E100k `-2d` ends
  // in another partition (-0.09% and +0.02% in bits).
  constexpr double kRepairStallGain = 1e-5;

} // namespace

double ColumnarHierarchy::optimizeTwoLevelStack()
{
  m_search.optimizeTwoLevel();

  // Materialize the partition as a two-level stack so the stack-based helpers
  // (codelength, coarsening, toNodePaths) apply.
  m_stack.setFlat(m_search.leafTopModule(), static_cast<int>(m_search.numTopModules()));

  double L = hierarchicalCodelengthFromStack();
  regroupMergeAndRetune(L);
  return L;
}

void ColumnarHierarchy::regroupMergeAndRetune(double& L)
{
  double before = L;
  // Leaves of one module that share an attribute and link mostly into another
  // module, moved together: the one move of this pipeline that a leaf cannot
  // make alone and a merge cannot make at all. Once per trial; the winner's
  // repair repeats it (splitTopModules).
  moveAttributeGroups(L);
  // Module-merge coarsening within the root: a no-op for the base objective
  // (merging only lengthens the base codelength; the top regroup needs an
  // interior level), but the memory/meta/lossy corrections reward merges the
  // leaf-level move loop cannot reach — the same reason the hierarchical
  // searches run it.
  coarsenModules(L, 1000);

  // Interleave the merge with a seeded leaf fine-tune: a group move or a
  // correction-driven merge reshapes the modules far from where the leaf move
  // loop last saw them (air30k: K 1344 -> 328), so re-tuning the leaves inside
  // the new structure recovers most of the remaining gap to the OO -2 optimum,
  // and the tuned partition can enable further merges. Alternate until the pair
  // stops improving. The base objective never enters (it has no attribute groups
  // and its merge is a no-op, so the loop condition fails immediately and the
  // already-converged fine-tune is not repeated). The other piece sources of the
  // subdivision operator are NOT part of the per-trial pipeline — they are the
  // expensive discovery step, spent once on the winning trial
  // (deepRepairTwoLevelStack).
  for (int round = 0; round < 100 && L < before - kMinImprovement; ++round) {
    const bool tuned = retuneLeavesWithinModules(L, false);
    before = L;
    coarsenModules(L, 1000);
    if (!tuned && L >= before - kMinImprovement)
      break;
  }
}

bool ColumnarHierarchy::removeUnprofitableLeafLevels(double& L, double bar)
{
  if (m_stack.numLevels() < 3)
    return false;
  ColumnarStack::Attempt attempt(m_stack);
  double after = L;
  while (m_stack.numLevels() >= 3 && gatedStep(after, [&] {
           m_stack.removeLevel(1);
           return true;
         })) {
  }
  if (after < L && after < bar - kMinImprovement) {
    attempt.keep();
    L = after;
    return true;
  }
  return false;
}

void ColumnarHierarchy::offerBuildAsFlatStart(double buildL, double& flatEst, IdVector<int>& flatTop, int& flatK)
{
  ColumnarStack::Attempt attempt(m_stack);
  double est = buildL;
  if (removeUnprofitableLeafLevels(est, flatEst) && m_stack.numLevels() == 2) {
    flatEst = est;
    flatTop = m_stack.assign(0);
    flatK = m_stack.size(1);
  }
}

void ColumnarHierarchy::removeUnprofitableLeafLevelsAndTune(double& L)
{
  if (!removeUnprofitableLeafLevels(L, oneLevelCodelength()) || m_stack.numLevels() != 2)
    return;
  m_bottomConverged = true;
  while (retuneLeavesWithinModules(L, false)) {
    pollInterrupt();
  }
  regroupMergeAndRetune(L);
}

double ColumnarHierarchy::completeFlatFromAggregation(IdVector<int> aggTop, int aggK)
{
  // Complete the flat two-level pipeline from the probe's converged
  // aggregation partition (m_search.optimizeTwoLevel(0, false)): materialize the
  // stack, run the deferred leaf fine-tune to convergence, then the tail of
  // optimizeTwoLevelStack (regroupMergeAndRetune). This is the expensive
  // leaf-level half the probe skipped; a flat-first trial pays it only when the
  // probe says the flat basin is competitive.
  m_stack.setFlat(std::move(aggTop), aggK);

  m_bottomConverged = true;
  double L = hierarchicalCodelengthFromStack();
  while (retuneLeavesWithinModules(L, false)) {
    pollInterrupt();
  }
  regroupMergeAndRetune(L);
  return L;
}

double ColumnarHierarchy::deepRepairTwoLevelStack(bool externalSeed)
{
  // Exploitation phase, run ONCE on the winning trial's partition
  // (seeded via seedHierarchyFromLeafPaths) instead of inside every trial:
  // the from-singletons split is the expensive discovery step, and spending
  // it on partitions that lose the best-of-N anyway is wasted search. Its
  // cost is one repair per run, amortizing with -N. Interleave the split
  // with the seeded leaf fine-tune and the merge until a round of the trio
  // stalls (below); every step is gated on the true stack codelength, so the
  // result is never worse than the seed.
  m_subClusterCache.clear();
  m_lastSinglesPieces.clear();
  m_freshSinglesProductive = true;
  // Did the search converge to a module of (nearly) the whole network? Decided on
  // the seed, not per round: the one-level fallback (a single module) is no search
  // result -- it stands in for trials that all ended worse -- and extracting
  // communities from it top-down, then from what remains, is the only operator
  // that leaves it (om3 E50000 `-d --regularized -N10`: 7.9697 -> 7.9312).
  {
    const int K = m_stack.size(1);
    IdVector<int> size(K, 0);
    for (const int module : m_stack.assign(0))
      ++size[module];
    const int largest = K > 0 ? *std::max_element(size.begin(), size.end()) : 0;
    m_seedHasWholeNetworkModule = K > 1 && largest >= kWholeNetworkModuleShare * nLeaves();
    m_seedIsOneModule = K == 1;
  }
  double L = hierarchicalCodelengthFromStack();
  const double seedL = L;
  double before = L;
  bool allowSingletons = true;
  int split = splitTopModules(L, allowSingletons, externalSeed);
  allowSingletons = split != 0;
  // A round is leaf re-tune, merge and split, and one that improves the
  // codelength by less than kRepairStallGain is a stall. It ends the repair
  // where no correction proposes targets (retuneLeavesWithinModules). Where one
  // does, they are the last step: the re-tune after a stall offers them, and
  // what they move gets the merge and the split. The repair ends when that
  // re-tune gains less than a stall, or the merge and the split after it do:
  // the leaves are then where a leaf loop with the targets left them, and a
  // further round would only confirm it. Otherwise the rounds go on. Up to its
  // first stall the repair is the repair without them: the merge has had its
  // say on the partition before they take away what it works with.
  const double stallGain = std::max(kMinImprovement, kRepairStallGain * L);
  const bool targets = m_search.correctionsProposeTargets();
  // A first split that stalls is followed by a merge, and the two count as a
  // round: a seed neither changes, as a two-level trial leaves its winner, gets
  // the targets in the first re-tune, not in a second after a round that
  // repeats the trial's last.
  bool stalled = false;
  if (targets && seedL - L < stallGain) {
    before = L;
    coarsenModules(L, 1000, false, externalSeed);
    if (L < before - kMinImprovement)
      allowSingletons = true;
    stalled = seedL - L < stallGain;
  }
  for (int round = 0; round < 100; ++round) {
    const double roundStart = L;
    const bool offered = stalled;
    const bool tuned = retuneLeavesWithinModules(L, offered);
    if (offered && roundStart - L < stallGain)
      break;
    const double tunedL = L;
    before = L;
    coarsenModules(L, 1000, false, externalSeed);
    if (tuned || L < before - kMinImprovement)
      allowSingletons = true;
    split = splitTopModules(L, allowSingletons, externalSeed);
    allowSingletons = split != 0;
    if (offered && tunedL - L < stallGain)
      break;
    stalled = roundStart - L < stallGain;
    if (stalled && !targets)
      break;
  }
  return L;
}

bool ColumnarHierarchy::recombinePieces(double& L, const IdVector<int>& leafToPiece, const IdVector<int>& pieceParent)
{
  // Recombination: a seeded module-level move loop over the pieces — the
  // module-scale analog of the leaf fine-tune. Corrections act on aggregated
  // units through their per-unit aggregates, so a piece peels off its module
  // only when the true augmented objective says so. Gated on the true stack
  // codelength (revert if not improving).
  const int nPieces = static_cast<int>(pieceParent.size());
  if (nPieces == m_stack.size(1))
    return false; // every module is a single piece: nothing to split
  const IdVector<int>& module = m_search.moveUnits(m_search.flow().aggregate(leaf0(), leafToPiece, nPieces), pieceParent, &leafToPiece);

  // Fast reject: no piece ended up outside its seeded module — the stack is
  // untouched, so no rebuild or evaluation is needed. This is the common
  // case in the convergence tail, where each round pays only the piece
  // aggregation and one settled move-loop sweep.
  if (module == pieceParent)
    return false;

  const Renumbering newId(module, m_search.activeLevel().n);
  return gatedStep(L, [&] {
    m_stack.setModules(0, newId.of(module, leafToPiece), newId.size());
    return true;
  });
}

bool ColumnarHierarchy::moveAttributeGroups(double& L)
{
  // An attribute codebook (Mem: the physical node's, Meta: the category's) makes
  // a leaf pay for leaving the other leaves of its attribute behind, so a leaf
  // whose links lead mostly into another module can be held where it is by that
  // price alone. The leaves of one module that share an attribute AND that other
  // module pay it once between them: the group can leave at a profit where no
  // member can (on a dense journal network: 100-200 state nodes of one journal in
  // the wrong field module; 1,094 such groups move in one trial for 0.06 bits,
  // and the leaf re-tune after them finds another 0.015).
  //
  // Pieces for recombinePieces: every such group of two or more leaves, and the
  // rest of each module as one piece. A single leaf is no group: the leaf loop
  // has already priced its move.
  IdVector<const IdVector<int>*> attributes;
  for (auto& cp : corrections())
    if (m_search.inMoveLoop(*cp) && cp->participatesInModuleMoves() && cp->leafAttribute() != nullptr)
      attributes.push_back(cp->leafAttribute());
  if (attributes.empty())
    return false;

  const Level& leaf = leaf0();
  const int n = nLeaves();
  const int K = m_stack.size(1);

  // Group id per leaf, or -1 for a leaf that links at least as much into its own
  // module as into any other. A group is (module, preferred module, attributes).
  IdVector<std::unordered_map<std::uint64_t, int>> ids(attributes.size() + 1);
  auto idOf = [](std::unordered_map<std::uint64_t, int>& map, std::uint64_t key) {
    return map.emplace(key, static_cast<int>(map.size())).first->second;
  };
  IdVector<int> leafGroup(n, -1);
  IdVector<int> groupSize;
  IdVector<double> linkFlow(K, 0.0);
  IdVector<int> touched;
  for (int i = 0; i < n; ++i) {
    const int own = m_stack.leafModule(i);
    touched.clear();
    auto add = [&](int neighbour, double flow) {
      const int m = m_stack.leafModule(neighbour);
      if (linkFlow[m] == 0.0)
        touched.push_back(m);
      linkFlow[m] += flow;
    };
    for (const auto k : rowPositions(leaf.outStart, i))
      add(leaf.outTarget[k], leaf.outFlow[k]);
    for (const auto k : rowPositions(leaf.inStart, i))
      add(leaf.inTarget[k], leaf.inFlow[k]);
    // The module most of the leaf's link flow leads into or comes from: its own on
    // a tie with it, the smallest id on a tie between others.
    int preferred = own;
    double most = linkFlow[own];
    for (int m : touched)
      if (linkFlow[m] > most || (linkFlow[m] == most && preferred != own && m < preferred)) {
        most = linkFlow[m];
        preferred = m;
      }
    for (int m : touched)
      linkFlow[m] = 0.0;
    if (preferred == own)
      continue;
    int g = idOf(ids[0], static_cast<std::uint64_t>(own) * static_cast<std::uint64_t>(K) + static_cast<std::uint64_t>(preferred));
    for (std::size_t a = 0; a < attributes.size(); ++a)
      g = idOf(ids[a + 1], (static_cast<std::uint64_t>(g) << 32) | static_cast<std::uint32_t>((*attributes[a])[i]));
    leafGroup[i] = g;
    if (g == static_cast<int>(groupSize.size()))
      groupSize.push_back(0);
    ++groupSize[g];
  }

  IdVector<int> leafToPiece(n);
  IdVector<int> pieceParent;
  IdVector<int> restOf(K, -1); // module -> the piece of its leaves outside every group
  IdVector<int> pieceOf(groupSize.size(), -1);
  bool anyGroup = false;
  for (int i = 0; i < n; ++i) {
    const int own = m_stack.leafModule(i);
    const bool grouped = leafGroup[i] >= 0 && groupSize[leafGroup[i]] > 1;
    int& piece = grouped ? pieceOf[leafGroup[i]] : restOf[own];
    if (piece < 0) {
      piece = static_cast<int>(pieceParent.size());
      pieceParent.push_back(own);
    }
    leafToPiece[i] = piece;
    anyGroup = anyGroup || grouped;
  }
  return anyGroup && recombinePieces(L, leafToPiece, pieceParent);
}

int ColumnarHierarchy::splitTopModules(double& L, bool allowSingletons, bool externalSeed)
{
  // Merge overshoot only exists where module-move-capable corrections drive
  // the aggregation (the base merge is a no-op), and the recombination loop
  // needs their module-level deltas — skip entirely otherwise, keeping base
  // networks bit-exact at zero cost.
  IdVector<ColumnarCorrection*> unitCorr;
  for (auto& cp : corrections())
    if (m_search.inMoveLoop(*cp) && cp->participatesInModuleMoves())
      unitCorr.push_back(cp.get());
  // ...except on an externally seeded partition, whose modules the engine did not
  // build and can need subdividing under any objective (externalSeed).
  if (unitCorr.empty() && !externalSeed)
    return 0;

  const int K = m_stack.size(1);
  auto recombine = [&](const IdVector<int>& leafToPiece, const IdVector<int>& pieceParent) {
    return recombinePieces(L, leafToPiece, pieceParent);
  };

  // Piece source 0 (cheap): attribute groups, the pieces every trial already
  // tried once (regroupMergeAndRetune). The repair's leaf re-tunes and merges
  // keep exposing new ones.
  if (moveAttributeGroups(L))
    return 1;

  // Intersect a global fine labeling with the current modules: pieces =
  // (label ∩ module), well-defined even after leaf tuning moved individual
  // leaves across module boundaries.
  auto intersectPieces = [&](const IdVector<int>& labels, IdVector<int>& leafToPiece, IdVector<int>& pieceParent) {
    std::unordered_map<long long, int> pieceId;
    pieceId.reserve(static_cast<std::size_t>(K) * 2);
    leafToPiece.resize(nLeaves());
    pieceParent.clear();
    for (int i = 0; i < nLeaves(); ++i) {
      const int mod = m_stack.leafModule(i);
      const long long key = static_cast<long long>(labels[i]) * (static_cast<long long>(K) + 1) + mod;
      auto res = pieceId.emplace(key, static_cast<int>(pieceParent.size()));
      if (res.second)
        pieceParent.push_back(mod);
      leafToPiece[i] = res.first->second;
    }
  };

  // Piece source 1 (cheap): the pass-1 building blocks — the finest quanta
  // the aggregation itself consumed. Re-sorting them undoes overshot merges
  // move by move where each step is downhill.
  IdVector<int> leafToPieceScratch;
  IdVector<int> pieceParentScratch;
  if (!m_search.leafBlocks().empty()) {
    intersectPieces(m_search.leafBlocks(), leafToPieceScratch, pieceParentScratch);
    if (recombine(leafToPieceScratch, pieceParentScratch))
      return 1;
  }

  // Piece source 2 (cheap): the last fresh from-singletons derivation,
  // projected onto the current partition. Community structure shifts little
  // between interleave rounds, so stale community pieces usually still
  // propose the right extractions — the expensive fresh derivation below
  // then only runs when the cheap sources are exhausted.
  if (!m_lastSinglesPieces.empty()) {
    intersectPieces(m_lastSinglesPieces, leafToPieceScratch, pieceParentScratch);
    if (recombine(leafToPieceScratch, pieceParentScratch))
      return 2;
  }
  // Fresh derivation is the expensive source: keep paying for it only while
  // it pays (malaria-like nets keep revealing new community splits round
  // after round; air30k-like nets get nothing beyond the first derivation).
  // "Pays" is measured against its cost below (kFreshYieldPerNetwork).
  if (!m_freshDiscovery || !allowSingletons || (!m_lastSinglesPieces.empty() && !m_freshSinglesProductive))
    return 0;

  // Piece source 2 (decisive): from-singletons sub-clustering within each
  // module — community-granularity pieces, so extracting a whole community
  // from an over-merged module is a single gated move (block-granularity
  // pieces face the same uphill barrier as single leaves when a split's
  // intermediate states are worse).
  const Groups leavesPer(m_stack.assign(0), K);
  IdVector<int> S; // the leaves of the module at hand
  IdVector<int> leafToPiece(nLeaves(), -1);
  IdVector<int> pieceParent;
  IdVector<int> loc(nLeaves(), -1);
  IdVector<int> localAssign;
  // A module holding (nearly) the whole network stays one piece when the search
  // converged to such a module (m_seedHasWholeNetworkModule): re-deriving it
  // repeats that whole-network search. On the regularized om5-om8 E100000 winners
  // (one module of 99% of the states plus crumbs) each re-derivation cost 0.4 s --
  // as much as the trial -- for <= 0.02% in bits.
  const double wholeNetworkModule = m_seedHasWholeNetworkModule ? kWholeNetworkModuleShare * nLeaves() : std::numeric_limits<double>::infinity();
  std::size_t rederivedLeaves = 0;
  for (int P = 0; P < K; ++P) {
    S.assign(leavesPer[P].begin(), leavesPer[P].end());
    if (S.empty())
      continue;
    if (S.size() == 1 || static_cast<double>(S.size()) >= wholeNetworkModule) {
      const int piece = static_cast<int>(pieceParent.size());
      for (int i : S)
        leafToPiece[i] = piece;
      pieceParent.push_back(P);
      continue;
    }
    // A module's sub-clustering depends only on its own leaf set (its exit is
    // the crossing flow of its members), so unchanged modules reuse the
    // result from earlier rounds — typically only the modules a split/merge/
    // re-tune touched are re-clustered.
    int Ksub;
    auto it = m_subClusterCache.find(S);
    if (it != m_subClusterCache.end()) {
      Ksub = it->second.first;
      localAssign = it->second.second;
    } else {
      // Proposal granularity: skip the sub-optimize's fine-tune — the pieces
      // only need to separate communities, and the gated recombination plus
      // the interleaved leaf re-tune do the polishing. On a one-module seed
      // stop at its pass-1 building blocks: what the extraction peels off the
      // one-level fallback are tight groups of a few states (om3 E50000
      // `--regularized`: 48 groups of 3-23 states around one module of 99% of
      // them), finer than the aggregated pieces (~95 states there), and the
      // aggregation passes are about two thirds of a derivation's cost. The
      // aggregated pieces expose only a few such groups per derivation, by chance,
      // so the repair would aggregate the whole remainder round after round.
      Ksub = subClusterLeaves(S, m_stack.level(1).exit[P], loc, localAssign, false, m_seedIsOneModule ? 1u : 0u);
      m_subClusterCache.emplace(S, std::make_pair(Ksub, localAssign));
      rederivedLeaves += S.size();
    }
    const int base = static_cast<int>(pieceParent.size());
    for (std::size_t j = 0; j < S.size(); ++j)
      leafToPiece[S[j]] = base + localAssign[j];
    pieceParent.insert(pieceParent.end(), static_cast<std::size_t>(Ksub), P);
  }
  m_lastSinglesPieces = leafToPiece;
  const double beforeSingles = L;
  const bool singlesImproved = recombine(leafToPiece, pieceParent);
  // Another fresh derivation only while this one bought its cost: a share of the
  // codelength proportional to the share of the network it re-clustered. After
  // the leaf re-tune nearly every module differs by a few leaves, so each round
  // re-clusters ~all of it; on om5 `-d --regularized` the rounds after the first
  // bought 0.0003-0.005% each at 0.4 s apiece.
  // Block-granularity extraction from a one-module seed buys more per round at a
  // fraction of the cost, so the 1e-4 bar lets it run many rounds that each buy
  // ~0.01%; there it has to buy kFreshYieldOneModule instead, which is 0.02-0.07% in
  // bits short of running on.
  const double yield = m_seedIsOneModule ? kFreshYieldOneModule : kFreshYieldPerNetwork;
  const double cost = yield * beforeSingles * static_cast<double>(rederivedLeaves) / nLeaves();
  m_freshSinglesProductive = singlesImproved && beforeSingles - L >= cost;
  return singlesImproved ? 2 : 0;
}

double ColumnarHierarchy::deepRepairHierarchicalStack()
{
  // Once-per-run repair of a DEEP winner: the hierarchical split operator interleaved with the module coarsening on the best-of-N
  // hierarchy, mirroring deepRepairTwoLevelStack's role for flat winners.
  // Every step is gated on the true stack codelength, so the result is never
  // worse than the seed.
  // One pass is enough: running the interleave again with the piece sources
  // re-armed changes no codelength on the benchmark networks.
  m_subClusterCache.clear();
  m_lastSinglesPieces.clear();
  m_lastLevelPieces.clear();
  m_levelFreshProductive.clear();
  m_freshSinglesProductive = true;
  double L = hierarchicalCodelengthFromStack();
  coarsenModules(L, 1000, true);
  return L;
}

int ColumnarHierarchy::splitLevelModules(int k, double& L)
{
  const int top = m_stack.topLevel();
  if (k < 0 || k + 1 > top)
    return 0; // level k+1 must be a module level of the stack
  const int nU = m_stack.size(k);
  const int K = m_stack.size(k + 1);
  if (nU <= 1 || K >= nU)
    return 0; // every module already holds a single child: nothing to subdivide

  const bool interior = k > 0;

  // The level-k network in the space the level-(k+1) codebook actually uses:
  // leaves are coded by their flow, interior modules by their index rate q
  // (setIndexRateAsFlow, the up-build's transform). Only the move loop sees the
  // transform; the stack levels keep the true flows.
  Level moveBase = m_stack.level(k);
  if (interior)
    ColumnarBoundaryFlow::useEnterFlow(moveBase);

  if (static_cast<int>(m_lastLevelPieces.size()) <= k) {
    m_lastLevelPieces.resize(k + 1);
    m_levelFreshProductive.resize(k + 1, 1);
  }

  // Recombination: a seeded move loop over the pieces of the level-k network,
  // seeded at the current level-(k+1) modules. Pieces may move to any module,
  // including an empty one — group split and cross-parent relocation in one
  // operator. Gated on the true stack codelength (revert if not improving).
  auto recombine = [&](const IdVector<int>& unitToPiece, const IdVector<int>& pieceParent) -> bool {
    const int nPieces = static_cast<int>(pieceParent.size());
    if (nPieces == K)
      return false; // every module is a single piece: nothing to split
    // The move level has one module slot per piece, seeded at level-(k+1) module
    // ids. The stack drops a module a split empties (reaggregateFrom), so every
    // module holds a piece and every id has a slot.
    const IdVector<int>& seed = pieceParent;
    assert(*std::max_element(seed.begin(), seed.end()) < nPieces);
    Level pieces = m_search.flow().aggregate(moveBase, unitToPiece, nPieces);
    // Module-move-capable corrections score the LEAF module partition, so they
    // only participate when the level being re-sorted is the leaf level: a move
    // at an interior level leaves every leaf's module unchanged, hence the
    // correction unchanged. (Unlike splitTopModules, the presence of such a
    // correction is NOT a precondition — the hierarchical over-merge comes from
    // the enter-flow up-build, which runs on base networks too.)
    const IdVector<int>& module = m_search.moveUnits(std::move(pieces), seed, interior ? nullptr : &unitToPiece);

    // Fast reject: no piece ended up outside its seeded module — the stack is
    // untouched, so no rebuild or evaluation is needed.
    if (module == seed)
      return false;

    // Tentative from here: the checkpoint saves only the slots the rebuild
    // writes (the level-k assignment, the module->grandparent map and the levels
    // above k), by moving them aside rather than copying them.
    ColumnarStack::Attempt attempt(m_stack);
    const Renumbering newId(module, m_search.activeLevel().n);
    const int nk = newId.size();
    IdVector<int> newAK = newId.of(module, unitToPiece);

    if (k + 1 < top) {
      // A new module inherits the grandparent of the module its pieces
      // predominantly came from (by piece flow) — a group split stays in its
      // old grandparent, a relocation follows the module it joined. Ties break
      // on the lower grandparent id, so the map is order-independent.
      IdVector<std::unordered_map<int, double>> votes(nk);
      for (int p = 0; p < nPieces; ++p)
        votes[newId[module[p]]][m_stack.parent(k + 1, pieceParent[p])] += m_search.activeLevel().flow[p];
      IdVector<int> newAK1(nk, 0);
      for (int m = 0; m < nk; ++m) {
        int bestG = -1;
        double bestW = -1.0;
        for (const auto& kv : votes[m])
          if (kv.second > bestW || (kv.second == bestW && kv.first < bestG)) {
            bestW = kv.second;
            bestG = kv.first;
          }
        newAK1[m] = bestG < 0 ? 0 : bestG;
      }
      m_stack.setModules(k, std::move(newAK), nk, std::move(newAK1));
      // Re-aggregate every level above: a cross-grandparent relocation changes
      // their aggregates, and can leave a grandparent without children, which the
      // stack drops. An empty module costs nothing in the map equation, but a
      // module count such as the preferred-modules penalty would still see it.
      m_stack.reaggregateFrom(k + 1);
    } else {
      m_stack.setModules(k, std::move(newAK), nk);
    }

    const double splitL = hierarchicalCodelengthFromStack();
    if (splitL < L - kMinImprovement) {
      attempt.keep();
      L = splitL;
      return true;
    }
    return false;
  };

  // Intersect a finer labeling of the level-k units with the current modules:
  // pieces = (label ∩ module), well-defined even when the labeling has drifted.
  auto intersectPieces = [&](const IdVector<int>& labels, IdVector<int>& unitToPiece, IdVector<int>& pieceParent) {
    std::unordered_map<long long, int> pieceId;
    pieceId.reserve(static_cast<std::size_t>(K) * 2);
    unitToPiece.resize(nU);
    pieceParent.clear();
    for (int u = 0; u < nU; ++u) {
      const int mod = m_stack.parent(k, u);
      const long long key = static_cast<long long>(labels[u]) * (static_cast<long long>(K) + 1) + mod;
      auto res = pieceId.emplace(key, static_cast<int>(pieceParent.size()));
      if (res.second)
        pieceParent.push_back(mod);
      unitToPiece[u] = res.first->second;
    }
  };

  IdVector<int> scratchPieces;
  IdVector<int> scratchParent;

  // Piece source 1 (free, leaf level only): the pass-1 building blocks the
  // bottom aggregation consumed — the finest quanta already computed.
  if (!interior && static_cast<int>(m_search.leafBlocks().size()) == nU) {
    intersectPieces(m_search.leafBlocks(), scratchPieces, scratchParent);
    if (recombine(scratchPieces, scratchParent))
      return 1;
  }

  // Piece source 2 (free): the last derivation at this level, projected onto
  // the current partition. Structure shifts little between rounds, so stale
  // pieces usually still propose the right extractions.
  const IdVector<int>& lastPieces = interior ? m_lastLevelPieces[k] : m_lastSinglesPieces;
  if (static_cast<int>(lastPieces.size()) == nU) {
    intersectPieces(lastPieces, scratchPieces, scratchParent);
    if (recombine(scratchPieces, scratchParent))
      return 2;
  }

  // Piece source 3 (the expensive one at leaf level, module-scale and cheap
  // above it): a fresh from-singletons sub-clustering of each module's
  // children — community granularity, so extracting a whole community from an
  // over-merged module is a single gated move.
  const bool productive = interior ? m_levelFreshProductive[k] != 0 : m_freshSinglesProductive;
  if (!m_freshDiscovery || (static_cast<int>(lastPieces.size()) == nU && !productive))
    return 0;

  IdVector<int> unitToPiece(nU, -1);
  IdVector<int> pieceParent;
  const Groups childrenPer(m_stack.assign(k), K);
  IdVector<int> S; // the children of the module at hand
  IdVector<int> loc(nU, -1);
  IdVector<int> localAssign;
  for (int P = 0; P < K; ++P) {
    S.assign(childrenPer[P].begin(), childrenPer[P].end());
    if (S.empty())
      continue;
    if (S.size() == 1) {
      unitToPiece[S[0]] = static_cast<int>(pieceParent.size());
      pieceParent.push_back(P);
      continue;
    }
    int Ksub = 0;
    if (interior) {
      Ksub = subClusterUnits(m_stack.level(k), true, false, S, m_stack.level(k + 1).exit[P], loc, localAssign, false);
    } else {
      // A module's sub-clustering depends only on its own leaf set, so
      // unchanged modules reuse earlier rounds' result (memo shared with
      // splitTopModules; only the touched modules are re-clustered).
      auto it = m_subClusterCache.find(S);
      if (it != m_subClusterCache.end()) {
        Ksub = it->second.first;
        localAssign = it->second.second;
      } else {
        Ksub = subClusterLeaves(S, m_stack.level(1).exit[P], loc, localAssign, false);
        m_subClusterCache.emplace(S, std::make_pair(Ksub, localAssign));
      }
    }
    const int firstPiece = static_cast<int>(pieceParent.size());
    for (std::size_t j = 0; j < S.size(); ++j)
      unitToPiece[S[j]] = firstPiece + localAssign[j];
    pieceParent.insert(pieceParent.end(), static_cast<std::size_t>(Ksub), P);
  }
  const bool freshImproved = recombine(unitToPiece, pieceParent);
  if (interior) {
    m_lastLevelPieces[k] = std::move(unitToPiece);
    m_levelFreshProductive[k] = freshImproved ? 1 : 0;
  } else {
    m_lastSinglesPieces = std::move(unitToPiece);
    m_freshSinglesProductive = freshImproved;
  }
  return freshImproved ? 3 : 0;
}

bool ColumnarHierarchy::retuneLeavesWithinModules(double& L, bool proposeTargets)
{
  // Seeded leaf fine-tune across the current module level: re-run the leaf
  // move loop (corrections active) from the current assignment, rebuild the
  // module level, and keep the result only if it lowers the true stack codelength.
  const IdVector<int>& module = m_search.moveLeaves(m_stack.assign(0), proposeTargets);

  const Renumbering newId(module, m_search.activeLevel().n);
  return gatedStep(L, [&] {
    m_stack.setModules(0, newId.of(module), newId.size());
    return true;
  });
}

bool ColumnarHierarchy::seedHierarchyFromLeafPaths(const std::vector<std::vector<int>>& leafPaths)
{
  if (static_cast<int>(leafPaths.size()) != nLeaves() || !m_stack.setFromLeafPaths(leafPaths))
    return false;
  return true;
}

double ColumnarHierarchy::optimizeFromSeed(bool flat, unsigned int sweepLimit)
{
  if (!m_stack.hasModules())
    return std::numeric_limits<double>::infinity(); // nothing seeded

  // The split and merge operators earn their keep on a seed the engine did not
  // build, so every step below runs them as on an external seed.
  const bool flatSeed = m_stack.numLevels() == 2;

  // (1) POLISH the seed at its own granularity.
  //
  // A flat seed (a --two-level run, or a one-level-deep cluster file) gets the
  // two-level interleave: the from-singletons split, the seeded leaf re-tune and the
  // module merge, until the trio stops improving. The split is the operator that
  // matters for an EXTERNAL seed -- it subdivides a supplied module the engine would
  // never have built, the job the object-oriented coarseTune does with a sub-Infomap
  // per module.
  //
  // A deep seed gets the interior-layer refinement, whose k == 0 pass re-derives each
  // grandparent's leaf set from singletons -- the same subdivision, one level down --
  // followed by the module coarsening.
  double L = flatSeed
      ? deepRepairTwoLevelStack(true)
      : refineHierarchy(hierarchicalCodelengthFromStack(), sweepLimit, std::numeric_limits<double>::infinity(), true);
  if (flatSeed)
    // The interleave leaves the leaves at the two-level fixpoint, exactly as
    // completeFlatFromAggregation does.
    m_bottomConverged = true;
  if (flat)
    return L; // --two-level: there is no hierarchy to rebuild

  // (2) REBUILD the hierarchy above the polished bottom, and keep whichever of the
  // two is better.
  //
  // Polishing alone cannot move a level boundary: neither operator in (1) adds or
  // removes a level, so a seed whose SHAPE is wrong for the objective traps the search
  // at its own depth. A FLAT seed is the extreme case -- its bottom is its top, so the
  // whole hierarchy is missing. So take the polished leaf-module partition as the
  // bottom and grow the hierarchy over it with the ordinary enter-flow up-build, then
  // refine that. Measured on powergrid (`--seed 123 -N1 -c`), step (1) alone against
  // step (1) + this:
  //
  // | seed                          | polish only |   + rebuild |
  // |-------------------------------|------------:|------------:|
  // | flat, 339 modules (perturbed) | 5.587611395 | 4.738295187 |
  // | flat, 2 random modules        | 5.620992378 | 4.738600187 |
  // | its own tree cut to 3 levels  |  4.97282865 | 4.777177752 |
  // | its own tree (4-7 levels)     |  4.74974076 |  4.74974076 |
  //
  // -- so up to -15% on a flat seed, -3.9% on a mis-shaped deep one, and nothing lost
  // where the seed's own shape was already right (the last row: the rebuild loses the
  // gate and the polished stack is kept).
  //
  // This is the reading of "continue from this partition" that matches the
  // object-oriented warm start: there, coarseTune re-derives sub-modules inside each
  // module and the recursion rebuilds the structure above them, so the seed decides
  // where the search STARTS and at what granularity, not how many levels the answer
  // has. Keeping the polished stack as a gated candidate is the same
  // best-of-two-shapes the flat-first trial already does (see optimizeFlexible).
  ColumnarStack best = m_stack;
  double bestL = L;

  if (flatSeed) {
    // A flat seed's bottom IS its top, so there is nothing to build over yet. Stack a
    // pass-through copy of it, making the seed modules the leaves' GRANDPARENTS, and
    // re-derive each grandparent's leaf set from singletons: building blocks that
    // respect the seed but are finer than it, which is what the up-build consumes.
    const int K = m_stack.size(1);
    IdVector<int> ident(K);
    std::iota(ident.begin(), ident.end(), 0);
    m_stack.pushLevel(std::move(ident), K);
    if (!refineBottomWithinParents()) {
      // No module could be subdivided: the seed is already at leaf granularity, so
      // the up-build would consume the same bottom the polish converged on.
      m_stack = std::move(best);
      return bestL;
    }
  }

  // The rebuilt bottom is a fresh from-singletons derivation, not the converged flat
  // partition, so the leaf-layer refine below is not a re-solve (see m_bottomConverged).
  m_bottomConverged = false;
  const double rebuilt = refineHierarchy(buildHierarchyFromBottom(m_stack.assign(0), m_stack.size(1), 0), sweepLimit, std::numeric_limits<double>::infinity(), true);
  if (rebuilt < bestL - kMinImprovement)
    bestL = rebuilt;
  else
    m_stack = std::move(best);
  return bestL;
}

double ColumnarHierarchy::optimizeHierarchical(unsigned int bottomBlockLimit, unsigned int superAggLimit)
{
  // Bottom: leaves -> building blocks. With bottomBlockLimit > 0 we stop the
  // aggregation early (finer bottom) and skip fine-tune to preserve fineness;
  // with 0 we take the full two-level optimum with fine-tune.
  IdVector<int> bottom;
  const int bottomK = buildBottom(bottomBlockLimit, bottom);
  return buildHierarchyFromBottom(std::move(bottom), bottomK, superAggLimit);
}

int ColumnarHierarchy::targetTopModules() const
{
  int target = 0;
  for (const auto& c : corrections())
    target = std::max(target, c->targetTopModules());
  return target;
}

void ColumnarHierarchy::addTopLevelCorrections(ColumnarTwoLevel& opt) const
{
  for (const auto& c : corrections())
    if (auto copy = c->topLevelCopy())
      opt.addCorrection(std::move(copy));
}

int ColumnarHierarchy::buildBottom(unsigned int bottomBlockLimit, IdVector<int>& bottom)
{
  // The bottom is not the top of the hierarchy grown over it, so a correction that
  // charges only the top modules would steer it to the wrong count; the up-build
  // regroups toward that count instead (buildHierarchyFromBottom).
  m_search.setTopLevelSearch(false);
  m_search.optimizeTwoLevel(bottomBlockLimit, bottomBlockLimit == 0);
  m_search.setTopLevelSearch(true);
  bottom = m_search.leafTopModule();
  int bottomK = static_cast<int>(m_search.numTopModules());
  const int target = targetTopModules();
  if (bottomK >= target)
    return bottomK;
  // Coarser than the target: no level grown over it gets closer, so the top is
  // the leaf partition itself. Search it with the bias, from the unbiased bottom
  // and from singletons, and keep the better.
  const IdVector<int> unbiased = bottom;
  double bestL = m_search.optimizeTwoLevel(bottomBlockLimit, bottomBlockLimit == 0, &unbiased);
  bottom = m_search.leafTopModule();
  bottomK = static_cast<int>(m_search.numTopModules());
  if (m_search.optimizeTwoLevel(bottomBlockLimit, bottomBlockLimit == 0) < bestL - kMinImprovement) {
    bottom = m_search.leafTopModule();
    bottomK = static_cast<int>(m_search.numTopModules());
  }
  return bottomK;
}

// Grow the multi-level hierarchy from an ALREADY-BUILT bottom two-level (a
// leaf -> module assignment with bottomK modules) using the enter-flow
// super-search. Independent of how the bottom was found, so optimizeColumnar
// builds the bottom once and calls this per up-merge strategy (superAggLimit) —
// the bottom is identical across strategies (superAgg only shapes the up-build),
// so recomputing it was waste. Repeated calls from the same bottom are
// deterministic and produce the same result as a full rebuild.
double ColumnarHierarchy::buildHierarchyFromBottom(IdVector<int> bottom, int bottomK, unsigned int superAggLimit, std::unique_ptr<ColumnarTwoLevel>* firstSuper)
{
  using infomath::plogp;

  // The last strategy's stack may stand on this very bottom: keep its bottom level then.
  if (m_stack.hasModules() && m_stack.size(1) == bottomK && m_stack.assign(0) == bottom)
    m_stack.keepBottomLevel();
  else
    m_stack.setFlat(std::move(bottom), bottomK);

  // The super-network over the current top modules. Enter-flow transform: its node
  // flow is the module's index rate q; enter/exit, the teleport aggregates and the
  // edges are the module's inter-module quantities, carried through unchanged.
  // curIndexCodelength receives the current top-level index codebook (flat):
  // plogp(sum q) - sum plogp(q), over the same index rates a super-search
  // optimizes (superNet.flow), so the two sides of its comparison measure the same
  // codebook.
  auto superNetwork = [&](double& curIndexCodelength) {
    Level superNet = m_stack.level(m_stack.topLevel());
    ColumnarBoundaryFlow::useEnterFlow(superNet);
    double sumEnter = 0.0, sumPlogpEnter = 0.0;
    for (double q : superNet.flow) {
      sumEnter += q;
      sumPlogpEnter += plogp(q);
    }
    curIndexCodelength = plogp(sumEnter) - sumPlogpEnter;
    return superNet;
  };

  // With a top-module target the levels grow without it while they stay at
  // or above the target; the last unbiased super partition seeds the crossing
  // regroup below.
  const int target = targetTopModules();
  IdVector<int> lastSuper;
  int lastSuperK = 0;

  // Grow up with the enter-flow super-search while it shortens the index code.
  while (m_stack.numTopModules() > 1) {
    pollInterrupt();
    double curIndexCodelength = 0.0;
    Level superNet = superNetwork(curIndexCodelength);

    auto superSearch = std::make_unique<ColumnarTwoLevel>();
    ColumnarTwoLevel& superOpt = *superSearch;
    superOpt.setRun(m_search.run());
    superOpt.buildFromLevel(std::move(superNet), m_search.flow(), m_search.seed(), 0.0);
    const bool sharesPass1 = firstSuper != nullptr && m_stack.numLevels() == 2;
    if (sharesPass1) {
      if (*firstSuper != nullptr)
        superOpt.adoptPass1State(**firstSuper);
      else
        superOpt.setKeepPass1State(true);
      firstSuper->reset();
    }
    // Conservative up-build (superAggLimit > 0): fewer aggregation passes per
    // super-level so we don't collapse the whole level in one greedy jump —
    // more, finer super-levels for the down-sweep to tune and (later) collapse.
    const double superCodelength = superAggLimit > 0
        ? superOpt.optimizeTwoLevel(superAggLimit, false)
        : superOpt.optimizeTwoLevel();
    const unsigned int superK = superOpt.numTopModules();
    if (target > 0) {
      lastSuper = superOpt.leafTopModule();
      lastSuperK = static_cast<int>(superK);
    }
    IdVector<int> superModule = superOpt.leafTopModule();
    if (sharesPass1)
      *firstSuper = std::move(superSearch);

    const bool trivial = superK <= 1 || static_cast<int>(superK) == m_stack.numTopModules();
    if (trivial || superCodelength >= curIndexCodelength - kMinImprovement)
      break;
    // Below the target: the crossing lies between the current top and this level.
    if (static_cast<int>(superK) < target)
      break;

    m_stack.pushLevel(std::move(superModule), static_cast<int>(superK));
  }

  // Crossing regroup: the top is still above the target, so group its modules
  // with the bias, from singletons and from the last unbiased super partition, and
  // push the better one if it beats leaving the top as it is -- index codebook
  // plus |T - target|. Never a level further from the target than the top.
  const int T = m_stack.numTopModules();
  if (target > 0 && T > target) {
    pollInterrupt();
    double curIndexCodelength = 0.0;
    ColumnarTwoLevel superOpt;
    superOpt.setRun(m_search.run());
    superOpt.buildFromLevel(superNetwork(curIndexCodelength), m_search.flow(), m_search.seed(), 0.0);
    addTopLevelCorrections(superOpt);
    double bestL = superOpt.optimizeTwoLevel();
    IdVector<int> best = superOpt.leafTopModule();
    int bestK = static_cast<int>(superOpt.numTopModules());
    if (lastSuperK > 1 && lastSuperK < T) {
      const double seededL = superOpt.optimizeTwoLevel(0, true, &lastSuper);
      if (seededL < bestL - kMinImprovement) {
        bestL = seededL;
        best = superOpt.leafTopModule();
        bestK = static_cast<int>(superOpt.numTopModules());
      }
    }
    if (bestK > 1 && bestK < T && std::abs(bestK - target) <= T - target
        && bestL < curIndexCodelength + (T - target) - kMinImprovement)
      m_stack.pushLevel(std::move(best), bestK);
  }

  return hierarchicalCodelengthFromStack();
}

void ColumnarHierarchy::addSlicedLeafCorrections(ColumnarTwoLevel& subOpt, const IdVector<int>& globalLeafIds) const
{
  for (const auto& c : corrections()) {
    if (!c->participatesInMoveLoop())
      continue; // structural (e.g. Bias): gating-only, not part of the refine
    auto sliced = c->sliceForLeaves(globalLeafIds);
    if (sliced)
      subOpt.addCorrection(std::move(sliced));
  }
}

bool ColumnarHierarchy::buildPartialSeed(const Level& sub, const IdVector<int>& S, const IdVector<int>& assign, IdVector<int>& seed) const
{
  const int nP = sub.n;
  if (nP <= 1)
    return false; // a single unit has nothing to re-place

  IdVector<char> released(nP, 0);
  // loose[j]: how weakly j's current module holds it, the share of its link flow
  // inside the grandparent that crosses the module's boundary. Units without such
  // flow count as fully loose, so they are the first to be released rather than
  // silently locked.
  IdVector<double> loose(nP, 1.0);
  for (int j = 0; j < nP; ++j) {
    const int mj = assign[S[j]];
    double tot = 0.0, out = 0.0;
    for (const auto e : rowPositions(sub.outStart, j)) {
      tot += sub.outFlow[e];
      if (assign[S[sub.outTarget[e]]] != mj)
        out += sub.outFlow[e];
    }
    for (const auto e : rowPositions(sub.inStart, j)) {
      tot += sub.inFlow[e];
      if (assign[S[sub.inTarget[e]]] != mj)
        out += sub.inFlow[e];
    }
    if (tot > 0.0)
      loose[j] = out / tot;
  }
  const int numReleased = static_cast<int>(std::llround(kPartialSeedRelease * nP));
  IdVector<int> order(nP);
  std::iota(order.begin(), order.end(), 0);
  // Loosest first; the local index breaks ties, so the selection is deterministic.
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return loose[a] > loose[b]; });
  for (int r = 0; r < numReleased; ++r)
    released[order[r]] = 1;

  // Compact the LOCKED units' modules to 0..K-1, then hand each released unit a
  // fresh id K, K+1, ... . locked + released <= nP, so every id stays inside the
  // sub-network's module id space and seedAssignment can rebuild m_emptyModules
  // from the resulting membership counts.
  seed.assign(nP, -1);
  std::unordered_map<int, int> toLocal;
  for (int j = 0; j < nP; ++j) {
    if (released[j])
      continue;
    const int mod = assign[S[j]];
    seed[j] = toLocal.emplace(mod, static_cast<int>(toLocal.size())).first->second;
  }
  int next = static_cast<int>(toLocal.size());
  for (int j = 0; j < nP; ++j)
    if (released[j])
      seed[j] = next++;
  return true;
}

int ColumnarHierarchy::subClusterLeaves(const IdVector<int>& S, double parentExit, IdVector<int>& loc, IdVector<int>& localAssign, bool fineTune, unsigned int maxAggPasses)
{
  return subClusterUnits(leaf0(), false, true, S, parentExit, loc, localAssign, fineTune, maxAggPasses);
}

int ColumnarHierarchy::subClusterUnits(const Level& base, bool interior, bool sliceCorrections, const IdVector<int>& S, double parentExit, IdVector<int>& loc, IdVector<int>& localAssign, bool fineTune, unsigned int maxAggPasses)
{
  // Build the parent's internal sub-network over its children (global flow --
  // or enter flow for interior units, whose codeword usage is the enter flow --
  // and the edges internal to the parent).
  Level sub = ColumnarBoundaryFlow::slice(base, S, interior ? ColumnarBoundaryFlow::UnitFlow::enters : ColumnarBoundaryFlow::UnitFlow::visits, loc);

  // Optimal in-context two-level of the parent's children (its exit is the
  // sub-network exit), objective-aware at leaf level: slice Meta/Mem to the
  // leaves so the re-partition optimizes base + correction, not just gates on
  // it. Interior levels stay first-order (as refineLayerWithinGrandparent).
  ColumnarTwoLevel subOpt;
  subOpt.setRun(m_search.run());
  subOpt.buildFromLevel(std::move(sub), m_search.flow(), m_search.seed(), parentExit);
  subOpt.setRootLeaves(m_search.rootLeaves());
  if (sliceCorrections)
    addSlicedLeafCorrections(subOpt, S);
  subOpt.optimizeTwoLevel(maxAggPasses, fineTune);
  localAssign.assign(subOpt.leafTopModule().begin(), subOpt.leafTopModule().end());
  const int Ksub = static_cast<int>(subOpt.numTopModules());
  return Ksub;
}

bool ColumnarHierarchy::refineBottomWithinParents()
{
  if (m_stack.numLevels() < 3)
    return false; // no super-structure to refine within

  const IdVector<int>& a0 = m_stack.assign(0); // leaf -> L1
  const IdVector<int>& a1 = m_stack.assign(1); // L1 -> L2
  const int numL2 = m_stack.size(2);

  // Group leaves by their level-2 module (the parent to refine within).
  const Groups leavesPer(valuesAt(a1, a0), numL2);
  IdVector<int> S; // the leaves of the parent at hand

  IdVector<int> newA0(nLeaves(), -1); // leaf -> new L1'
  IdVector<int> newA1; // new L1' -> L2
  int nextL1 = 0;
  IdVector<int> loc(nLeaves(), -1); // global leaf -> local id (reused per P)

  IdVector<int> subAssign;
  for (int P = 0; P < numL2; ++P) {
    S.assign(leavesPer[P].begin(), leavesPer[P].end());
    const int nP = static_cast<int>(S.size());
    if (nP == 0)
      continue;
    const int Ksub = subClusterLeaves(S, m_stack.level(2).exit[P], loc, subAssign, true);

    for (int j = 0; j < nP; ++j)
      newA0[S[j]] = nextL1 + subAssign[j];
    newA1.insert(newA1.end(), static_cast<std::size_t>(Ksub), P);
    nextL1 += Ksub;
  }

  // Replace the bottom level; levels 2+ are unchanged (same leaf sets per L2).
  m_stack.setModules(0, std::move(newA0), nextL1, std::move(newA1));
  return true;
}

void ColumnarHierarchy::coarsenModules(double& L, int maxSweeps, bool winnerSplit, bool externalSeed)
{
  // Each step is gated (gatedStep): kept only if it lowers the true
  // hierarchical codelength, else reverted. The checkpoint saves just the slots
  // a step writes, so a step that changes nothing costs nothing to gate.
  // The hierarchical split operator is the merge's dual. Only on stacks with a
  // real hierarchy — a two-level stack is the two-level search's own territory
  // (splitTopModules), which must stay untouched.
  const bool doSplit = winnerSplit && m_stack.numLevels() >= 3;
  // Per-level dirty flag: splitLevelModules(k) is deterministic given the
  // stack, so once it has rejected every source at level k it will keep
  // rejecting until some other operator changes the partition. Skipping the
  // repeat calls is free (identical trajectory) and it is most of the cost —
  // each attempt pays a piece aggregation over the whole level plus a settled
  // move loop, and the convergence tail is nothing but repeats.
  IdVector<char> splitDirty(doSplit ? m_stack.numLevels() : 0, 1);
  for (int sweep = 0; sweep < maxSweeps; ++sweep) {
    pollInterrupt();
    const bool merged = gatedStep(L, [&] { return mergeLeafModulesWithinParents(externalSeed); });
    const bool regrouped = gatedStep(L, [&] { return refineTopLayer(); });
    bool split = false;
    if (doSplit) {
      const int top = m_stack.topLevel();
      if (merged || regrouped)
        std::fill(splitDirty.begin(), splitDirty.end(), 1);
      // The leaf level only where an attribute correction makes it pay: on base
      // networks it accepts nothing and is the most expensive level, because
      // refineLayerWithinGrandparent(0) has just re-derived that partition from
      // singletons.
      for (int k = m_search.hasAttributeCorrections() ? 0 : 1; k + 1 <= top; ++k) {
        if (splitDirty[k] == 0)
          continue;
        if (splitLevelModules(k, L) != 0) {
          split = true;
          std::fill(splitDirty.begin(), splitDirty.end(), 1);
        } else {
          splitDirty[k] = 0;
        }
      }
    }
    if (!merged && !regrouped && !split)
      break;
  }
}

double ColumnarHierarchy::optimizeFlexible(unsigned int bottomBlockLimit, unsigned int sweepLimit)
{
  m_bottomConverged = false;
  double flatL = std::numeric_limits<double>::infinity();
  ColumnarStack flatStack;
  double L;
  if (m_flatFirstBottom) {
    // Flat-first trial (see setFlatFirstBottom): probe the flat basin with the
    // full aggregation only, build from the fine-blocks bottom of the same
    // pass-1 as usual, and complete the expensive leaf-level flat pipeline
    // only when the probe is competitive — then keep the better build and the
    // flat stack as a gated candidate (below).
    double flatEst = m_search.optimizeTwoLevel(0, false);
    const bool probeEscalated = m_search.regroupEscalated(); // same verdict as in optimizeColumnar
    IdVector<int> flatAggTop = m_search.leafTopModule();
    int flatAggK = static_cast<int>(m_search.numTopModules());
    int fineK = 0;
    for (int b : m_search.leafBlocks())
      if (b >= fineK)
        fineK = b + 1;
    L = buildHierarchyFromBottom(m_search.leafBlocks(), fineK, 0);
    offerBuildAsFlatStart(L, flatEst, flatAggTop, flatAggK);
    const bool complete = probeEscalated || flatEst < L * (1.0 + kFlatProbeMargin);
    if (complete) {
      ColumnarStack fine = m_stack;
      flatL = completeFlatFromAggregation(std::move(flatAggTop), flatAggK);
      flatStack = m_stack;
      const double buildFlat = buildHierarchyFromBottom(flatStack.assign(0), flatStack.size(1), 0);
      if (buildFlat < L - kMinImprovement) {
        L = buildFlat;
      } else {
        m_stack = std::move(fine);
        m_bottomConverged = false; // back on the fine-blocks bottom
      }
    }
  } else {
    L = optimizeHierarchical(bottomBlockLimit);
  }
  // Same verdict as optimizeColumnar's (see setAbandonDoomedBuild): a build
  // already worse than one module, with no completed flat candidate to beat it,
  // is handed back unrefined for the fallback and the run-level rescue.
  if (m_abandonDoomedBuild && !(flatL < L) && L > oneLevelCodelength())
    return L;
  // A single bottom re-partition within grandparents. refineBottomWithinParents
  // keeps every leaf inside its level-2 grandparent, so the leaf-set per
  // grandparent is invariant; re-running it re-partitions the same leaf-sets
  // within the same grandparents from singletons with the same seed, which is
  // idempotent (same reasoning as the single-interior-level case in
  // refineHierarchy). A second pass therefore only ever re-derives the same
  // partition to detect convergence — a full O(n_leaves) re-partition of pure
  // overhead — so one is enough.
  // Skipped on a converged flat bottom: refineBottomWithinParents IS the
  // leaf-layer re-derivation the flat pipeline already converged (see
  // m_bottomConverged).
  if (!m_bottomConverged && refineBottomWithinParents())
    L = std::min(L, hierarchicalCodelengthFromStack());
  removeUnprofitableLeafLevelsAndTune(L);
  if (m_abandonUnrecoveredBuild && !(flatL < L) && L > oneLevelCodelength())
    return L;
  // Coarsen (merge leaf modules + regroup the top), exactly as the converge
  // search does. Cheap (module-level, not leaf-level) and a no-op for the base
  // objective, but it is what the memory / metadata / lossy objectives need — a
  // fast search that skipped it landed far from the optimum on those (air30k
  // +14%). With it, -F matches converge on those objectives at a fraction of the
  // cost, and stays unchanged on base networks.
  coarsenModules(L, sweepLimit > 0 ? static_cast<int>(sweepLimit) : 1000);
  // Flat-first trial: the super-build may not pay for itself — keep the flat
  // two-level stack when it beats the refined hierarchy.
  if (flatL < L - kMinImprovement) {
    m_stack = std::move(flatStack);
    L = flatL;
  }
  return L;
}

const ColumnarHierarchy::ScoredStack& ColumnarHierarchy::scoredStack() const
{
  const std::uint64_t version = m_stack.version();
  for (int s : { m_scoredLast, 1 - m_scoredLast })
    if (m_scored[s].version == version) {
      m_scoredLast = s;
      return m_scored[s];
    }
  m_scoredLast = 1 - m_scoredLast; // replace the slot read longest ago
  ScoredStack& slot = m_scored[m_scoredLast];
  slot.total = scoreStack(m_stack, &slot.breakdown);
  slot.version = version;
  return slot;
}

IdVector<std::uint64_t> ColumnarHierarchy::unitHashes(int k) const
{
  IdVector<std::uint64_t> hash(nLeaves());
  for (int i = 0; i < nLeaves(); ++i)
    hash[i] = mixHash(static_cast<std::uint64_t>(i) + 1);
  for (int level = 0; level < k; ++level) {
    IdVector<std::uint64_t> up(m_stack.size(level + 1), 0);
    for (int u = 0; u < m_stack.size(level); ++u)
      up[m_stack.parent(level, u)] += hash[u];
    std::transform(up.begin(), up.end(), up.begin(), mixHash);
    hash = std::move(up);
  }
  return hash;
}

bool ColumnarHierarchy::refineLayerWithinGrandparent(int k, int sweep)
{
  const int top = m_stack.topLevel();
  if (k < 0 || k + 2 > top)
    return false; // need a layer-(k+2) grandparent to refine within

  const Level& base = m_stack.level(k); // layer-k units to re-partition
  const IdVector<int>& aC = m_stack.assign(k); // unit_k -> module_{k+1}
  const IdVector<int>& aP = m_stack.assign(k + 1); // module_{k+1} -> module_{k+2}
  const Level& grand = m_stack.level(k + 2);
  const int numGP = grand.n;
  const int nU = base.n;

  // Group units by their grandparent (layer k+2), the boundary they may not cross.
  const Groups unitsPer(valuesAt(aP, aC), numGP);
  IdVector<int> S; // the units of the grandparent at hand

  IdVector<int> newAC(nU, -1); // unit_k -> new module_{k+1}
  IdVector<int> newAP; // new module_{k+1} -> grandparent (module_{k+2})
  int nextMod = 0;
  IdVector<int> loc(nU, -1); // global unit -> local id (reused per grandparent)

  // Layer-0 units are leaves (two-level leaf objective: node flow = leaf flow).
  // Interior units are modules coded by the module-of-modules term, whose
  // codeword usage is the module's index rate q (its enter rate) — mirror the
  // up-build's enter-flow transform so grouping optimizes the right cost
  // instead of over-merging on total flow.
  const bool interior = (k > 0);

  // A re-sweep skips the grandparents that the previous refine of this layer
  // already re-partitioned and that nothing has touched since: their
  // content (the units' leaf sets and the partition inside) is what that refine
  // left. On interior layers only a re-sweep's own output counts as tried: the
  // first sweep re-derives every grandparent from singletons and a re-sweep from
  // a partial seed (buildPartialSeed), so the first re-sweep of a grandparent
  // can still find what the first sweep missed. On the leaf layer the first
  // sweep's output counts too, a speed-for-bits trade: few of those
  // first re-sweeps change anything, and leaf-layer sub-searches cost the most.
  const bool resweep = sweep > 0;
  const bool recordTried = resweep || k == 0;
  IdVector<std::uint64_t> unitHash;
  auto contentHashes = [&](const IdVector<int>& assignK, int numModules, const IdVector<int>& parentOf) {
    IdVector<std::uint64_t> moduleSum(numModules, 0), content(numGP, 0);
    for (int u = 0; u < nU; ++u)
      moduleSum[assignK[u]] += unitHash[u];
    for (int m = 0; m < numModules; ++m)
      content[parentOf[m]] += mixHash(moduleSum[m]);
    for (std::uint64_t& hash : content)
      hash = mixHash(hash + static_cast<std::uint64_t>(k));
    return content;
  };
  IdVector<std::uint64_t> inContent;
  if (static_cast<int>(m_resweptContent.size()) <= k)
    m_resweptContent.resize(k + 1);
  if (recordTried) {
    unitHash = unitHashes(k);
    inContent = contentHashes(aC, m_stack.size(k + 1), aP);
  }

  for (int G = 0; G < numGP; ++G) {
    S.assign(unitsPer[G].begin(), unitsPer[G].end());
    const int nP = static_cast<int>(S.size());
    if (nP == 0)
      continue;
    if (resweep && m_resweptContent[k].count(inContent[G]) != 0) {
      // Untouched since this layer's last refine: keep its partition.
      std::unordered_map<int, int> local;
      for (int u : S) {
        auto it = local.find(aC[u]);
        if (it == local.end()) {
          it = local.emplace(aC[u], nextMod++).first;
          newAP.push_back(G);
        }
        newAC[u] = it->second;
      }
      continue;
    }
    // Build G's internal sub-network over layer-k units (flow/enter/exit carried
    // from the units; only edges internal to G are kept).
    Level sub = ColumnarBoundaryFlow::slice(base, S, interior ? ColumnarBoundaryFlow::UnitFlow::enters : ColumnarBoundaryFlow::UnitFlow::visits, loc);

    // Optimal in-context two-level of G's units (G's exit = sub-network exit).
    // At k == 0 the units are leaves, so the leaf-shaping corrections apply and
    // are sliced to G's leaves; interior levels (k > 0) stay first-order (base).
    // Partial seeding: lock the cores of the layer-k partition inside G, release
    // its loose boundary as singletons for the sub-optimize to re-place. Read
    // `sub` here, before buildFromLevel takes ownership of its storage below.
    IdVector<int> seed;
    const IdVector<int>* seedPtr = nullptr;
    if (resweep && buildPartialSeed(sub, S, aC, seed))
      seedPtr = &seed;

    ColumnarTwoLevel subOpt;
    subOpt.setRun(m_search.run());
    subOpt.buildFromLevel(std::move(sub), m_search.flow(), m_search.seed(), grand.exit[G]);
    subOpt.setRootLeaves(m_search.rootLeaves());
    if (k == 0)
      addSlicedLeafCorrections(subOpt, S);
    // A re-sweep starts from a partial seed of a refined partition, so one
    // fine-tune pass keeps nearly all of what tuning to convergence finds.
    // The first sweep starts from singletons and keeps the full fine-tune.
    if (resweep)
      subOpt.setFineTunePassLimit(1);
    subOpt.optimizeTwoLevel(0, true, seedPtr);
    const IdVector<int>& subAssign = subOpt.leafTopModule();
    const int Ksub = static_cast<int>(subOpt.numTopModules());

    for (int j = 0; j < nP; ++j)
      newAC[S[j]] = nextMod + subAssign[j];
    newAP.insert(newAP.end(), static_cast<std::size_t>(Ksub), G);
    nextMod += Ksub;
  }

  // Keep or undo each grandparent on its own. Re-partitioning G's insides
  // changes only G's own codebook term and its child modules' terms (G's enter and
  // exit, and so every term above it, stay), so the per-module breakdowns of the
  // stack before and after the whole new layer give each grandparent's change.
  // Global terms (the preferred-modules penalty) are not split by grandparent;
  // the caller's gate prices the result as a whole.
  const IdVector<int> oldAC = aC; // copies: setModules replaces both
  const IdVector<int> oldAP = aP;
  const int oldK = m_stack.size(k + 1);
  columnar::StackBreakdown before, after;
  if (m_scoreCache)
    before = scoredStack().breakdown;
  else
    scoreStack(m_stack, &before);
  m_stack.setModules(k, newAC, nextMod, newAP);
  if (m_scoreCache)
    after = scoredStack().breakdown;
  else
    scoreStack(m_stack, &after);

  IdVector<double> delta(numGP);
  std::transform(after.moduleTerm[k + 2].begin(), after.moduleTerm[k + 2].end(), before.moduleTerm[k + 2].begin(), delta.begin(), std::minus<double>());
  for (int m = 0; m < nextMod; ++m)
    delta[newAP[m]] += after.moduleTerm[k + 1][m];
  for (int m = 0; m < oldK; ++m)
    delta[oldAP[m]] -= before.moduleTerm[k + 1][m];

  // Undo only the grandparents that got worse; an unchanged one (delta ~ 0) keeps
  // the new layer's copy of its old partition.
  IdVector<char> keep(numGP, 1);
  bool anyBetter = false;
  int numWorse = 0;
  for (int G = 0; G < numGP; ++G) {
    if (delta[G] < -columnar::kMinImprovement)
      anyBetter = true;
    else if (delta[G] > columnar::kMinImprovement) {
      keep[G] = 0;
      ++numWorse;
    }
  }
  // Record what this refine leaves in each grandparent (see recordTried above).
  std::unordered_set<std::uint64_t>& tried = m_resweptContent[k];
  tried.clear();
  if (recordTried) {
    const IdVector<std::uint64_t> newContent = contentHashes(newAC, nextMod, newAP);
    for (int G = 0; G < numGP; ++G)
      tried.insert(anyBetter && keep[G] ? newContent[G] : inContent[G]);
  }
  if (!anyBetter)
    return false; // nothing improves: the caller's gate restores the stack
  if (numWorse == 0)
    return true; // keep the whole new layer

  // Mixed: the improved grandparents take their new modules, the worse ones keep
  // their old ones.
  IdVector<int> mixedAC(nU);
  IdVector<int> mixedAP;
  IdVector<int> oldId(oldK, -1), newId(nextMod, -1);
  int K = 0;
  for (int u = 0; u < nU; ++u) {
    const int G = oldAP[oldAC[u]];
    int& id = keep[G] ? newId[newAC[u]] : oldId[oldAC[u]];
    if (id < 0) {
      id = K++;
      mixedAP.push_back(G);
    }
    mixedAC[u] = id;
  }
  m_stack.setModules(k, std::move(mixedAC), K, std::move(mixedAP));
  return true;
}

bool ColumnarHierarchy::refineTopLayer()
{
  const int top = m_stack.topLevel();
  if (top < 2)
    return false; // need a layer below the top (layer top-1) to regroup
  const int k = top - 1; // re-partition layer-k units into new top modules

  const Level& base = m_stack.level(k);
  const int nU = base.n;

  // One root group over all layer-k units; enter-flow transform (grouping
  // modules, whose codeword usage is the index rate q), root exit = 0.
  IdVector<int> all(nU);
  std::iota(all.begin(), all.end(), 0);
  IdVector<int> loc(nU, -1);
  Level sub = ColumnarBoundaryFlow::slice(base, all, ColumnarBoundaryFlow::UnitFlow::enters, loc);

  ColumnarTwoLevel subOpt;
  subOpt.setRun(m_search.run());
  subOpt.buildFromLevel(std::move(sub), m_search.flow(), m_search.seed(), 0.0);
  // Its modules become the top ones: price them with the top-level bias.
  addTopLevelCorrections(subOpt);
  subOpt.optimizeTwoLevel();
  const int Ksub = static_cast<int>(subOpt.numTopModules());
  if (Ksub <= 1 || Ksub == nU)
    return false; // no useful regrouping (trivial partition)

  m_stack.setModules(k, subOpt.leafTopModule(), Ksub);
  return true;
}

bool ColumnarHierarchy::mergeLeafModulesWithinParents(bool externalSeed)
{
  using infomath::plogp;
  if (!m_stack.hasModules())
    return false; // no module level to merge

  // Corrections that reward coarsening (Mem/Meta/Lossy). No participants => the
  // base objective, where any merge only raises the codelength: nothing to do.
  // Leaf modules are merged within their parent. With a level-2 grandparent each
  // leaf module has an explicit parent; in a two-level tree (e.g. lossy) the
  // parent is the root, i.e. one group whose codebook uses the top enter flows.
  // Only there are the leaf modules the top ones (inMoveLoop).
  const bool hasGrandparent = m_stack.numLevels() >= 3;
  IdVector<ColumnarCorrection*> corr;
  for (auto& c : corrections())
    if (c->inMoveLoop(!hasGrandparent))
      corr.push_back(c.get());
  // ...unless the partition is an external seed (externalSeed): "any merge only
  // raises the codelength" holds for a partition this engine's aggregation produced,
  // whose module-level move loop already settled every merge, not for an over-fine
  // cluster file. mergeCost below is the full base-objective delta, and the caller
  // gates each accepted sweep on the true stack codelength. On a 32-clique ring seeded
  // with its planted partition, merging adjacent cliques is the only move that helps
  // under --two-level, by 2.3% in bits.
  if (corr.empty() && !externalSeed)
    return false;

  const int K = m_stack.size(1); // leaf modules (level-0 -> 1)

  // Seed the corrections' per-module state at the current leaf-module partition.
  for (auto* c : corr) {
    c->initMoveLoop(m_stack.assign(0), K);
    c->prepareMerges(m_stack.assign(0), K);
  }

  // Mutable leaf-module aggregates + parent map + adjacency (crossing flow).
  IdVector<double> flow = m_stack.level(1).flow;
  IdVector<double> enter = m_stack.level(1).enter;
  IdVector<double> exit = m_stack.level(1).exit;
  IdVector<int> parent = hasGrandparent ? m_stack.assign(1) : IdVector<int>(K, 0);
  // The modules a module can merge with, and the link flow between the two in both
  // directions. Only modules of one parent merge, and parents stay, so links between
  // parents are left out. An entry may name a module that has merged since, and a module
  // more than once: gatherNeighbours puts a list in order before it is read.
  struct Neighbour {
    int module;
    double flow;
  };
  IdVector<IdVector<Neighbour>> neighbours(K);
  {
    const Level& L1 = m_stack.level(1);
    for (int a = 0; a < K; ++a)
      for (const auto e : rowPositions(L1.outStart, a)) {
        const int t = L1.outTarget[e];
        if (t == a || parent[t] != parent[a])
          continue;
        neighbours[a].push_back({ t, L1.outFlow[e] });
        neighbours[t].push_back({ a, L1.outFlow[e] });
      }
  }
  // enter/exit are total rates, so a merge subtracts the recorded-teleport flow
  // between the two modules exactly where it subtracts their link flow; without
  // it the pass would price a merge of modules with little link flow between them as
  // pure cost and reject merges the exact score accepts.
  TeleportSums tele;
  tele.reset(m_search.flow(), m_stack.level(1));

  // Parent module-of-modules "total use" = parent exit + sum of child enter.
  // The root's exit is 0 (whole-network codebook).
  IdVector<double> totalUse = hasGrandparent ? m_stack.level(2).exit : IdVector<double>(1, 0.0);
  for (int a = 0; a < K; ++a)
    totalUse[parent[a]] += enter[a];

  IdVector<char> alive(K, 1);
  IdVector<int> mergedInto(K);
  std::iota(mergedInto.begin(), mergedInto.end(), 0);
  // The module that x is part of now.
  const auto root = [&](int x) {
    while (mergedInto[x] != x) {
      mergedInto[x] = mergedInto[mergedInto[x]];
      x = mergedInto[x];
    }
    return x;
  };

  IdVector<int> slot(K, 0); // 1 + place in the list at hand, else 0
  const auto gatherNeighbours = [&](int a) -> IdVector<Neighbour>& {
    IdVector<Neighbour>& list = neighbours[a];
    int count = 0;
    for (const Neighbour entry : list) {
      const int m = root(entry.module);
      if (m == a)
        continue;
      if (slot[m] == 0) {
        list[count] = { m, entry.flow };
        slot[m] = ++count;
      } else {
        list[slot[m] - 1].flow += entry.flow;
      }
    }
    list.resize(count);
    for (const Neighbour& entry : list)
      slot[entry.module] = 0;
    return list;
  };

  // Delta of folding module a into module b (both alive, same parent), with flow w between
  // them, on the base objective.
  auto baseMergeCost = [&](int a, int b, double w) {
    const double flowB2 = flow[a] + flow[b];
    const double exitA = exit[a], exitB = exit[b];
    const double enterA = enter[a], enterB = enter[b];
    const double exitB2 = exit[a] + exit[b] - w;
    const double enterB2 = enter[a] + enter[b] - w;
    const double Ta = flow[a] + exitA, Tb = flow[b] + exitB, Tb2 = flowB2 + exitB2;
    // Level-1 leaf-module term: plogp(T) - plogp(exit) - sum_leaf plogp(flow);
    // the per-leaf sums cancel in the merge, leaving flows/exits only.
    const double dL1 = (plogp(Tb2) - plogp(Ta) - plogp(Tb))
        - (plogp(exitB2) - plogp(exitA) - plogp(exitB));
    // Parent module-of-modules term for the shared parent: its total use loses
    // the flow between a and b.
    const int p = parent[b];
    const double tu = totalUse[p];
    const double useDrop = w;
    const double dPar = (plogp(tu - useDrop) - plogp(tu))
        - (plogp(enterB2) - plogp(enterA) - plogp(enterB));
    return dL1 + dPar;
  };

  // Whether a module, or a neighbour of it, has changed since the module last found no
  // merge that pays. While neither has, it cannot find one: a merge elsewhere changes its
  // merges only through the parent's total use, which falls, and by the number of modules,
  // which a preferred number prices; both make a merge cost more the more have been done.
  IdVector<char> dirty(K, 1);
  int totalMerges = 0;
  bool anyPass = true;
  while (anyPass) {
    anyPass = false;
    for (int a = 0; a < K; ++a) {
      if (!alive[a] || !dirty[a])
        continue;
      dirty[a] = 0;
      int bestB = -1;
      double bestD = -kMinImprovement;
      double bestW = 0.0;
      for (const Neighbour& neighbour : gatherNeighbours(a)) {
        const int b = neighbour.module;
        const double w = neighbour.flow + tele.betweenModules(a, b);
        double d = baseMergeCost(a, b, w);
        // Most merges cost more than any correction can give back.
        double bound = d;
        for (auto* c : corr)
          bound += c->mergeDeltaLowerBound(a, b);
        if (bound >= bestD)
          continue;
        for (auto* c : corr)
          d += c->mergeDelta(a, b);
        if (d < bestD) {
          bestD = d;
          bestB = b;
          bestW = w;
        }
      }
      if (bestB < 0)
        continue;

      const int b = bestB;
      // Commit aggregates.
      flow[b] += flow[a];
      const double newExit = exit[a] + exit[b] - bestW;
      const double newEnter = enter[a] + enter[b] - bestW;
      exit[b] = newExit;
      enter[b] = newEnter;
      totalUse[parent[b]] -= bestW;
      tele.merge(a, b);
      for (auto* c : corr)
        c->applyMerge(a, b);
      alive[a] = 0;
      mergedInto[a] = b;
      neighbours[b].insert(neighbours[b].end(), neighbours[a].begin(), neighbours[a].end());
      IdVector<Neighbour>().swap(neighbours[a]);
      dirty[b] = 1;
      for (const Neighbour& neighbour : gatherNeighbours(b))
        dirty[neighbour.module] = 1;
      ++totalMerges;
      anyPass = true;
    }
  }

  if (totalMerges == 0)
    return false;

  // Rebuild the leaf-module level from the surviving modules.
  IdVector<int> newId(K, -1);
  int Knew = 0;
  for (int a = 0; a < K; ++a)
    if (alive[a])
      newId[a] = Knew++;
  IdVector<int> newA0(nLeaves());
  for (int i = 0; i < nLeaves(); ++i)
    newA0[i] = newId[root(m_stack.leafModule(i))];

  // In a 3+-level tree the merged leaf modules keep their (unchanged) parent; in
  // a two-level tree there is no parent-assignment level to rewrite.
  if (hasGrandparent) {
    IdVector<int> newA1(Knew);
    for (int a = 0; a < K; ++a)
      if (alive[a])
        newA1[newId[a]] = parent[a];
    m_stack.setModules(0, std::move(newA0), Knew, std::move(newA1));
  } else {
    m_stack.setModules(0, std::move(newA0), Knew);
  }
  return true;
}

double ColumnarHierarchy::refineHierarchy(double startL, unsigned int sweepLimit, double abandonAboveL, bool externalSeed)
{
  double L = startL;

  // sweepLimit caps the up/down tuning sweeps; 0 means run until convergence
  // (the loop breaks early on a no-improvement sweep regardless of the cap).
  const int maxSweeps = sweepLimit > 0 ? static_cast<int>(sweepLimit) : 1000;

  // Up/down sweep: refine each interior layer within its grandparent, bottom-up,
  // accepting a refine only if it lowers the true hierarchical codelength (the
  // interior refine optimizes a units-as-leaves proxy, so we gate on the real
  // objective and revert otherwise). Iterate whole sweeps until none improves.
  // Interior-layer refinement (up/down sweep): re-partition each interior layer
  // within its grandparent, to convergence. This is the expensive pass (the
  // k==0 refine re-partitions every leaf), so it runs ONCE here as a build
  // refinement. The module coarsening below only ever re-fragments a finished
  // interior partition (measured: such a refine always reverts), so it is not
  // worth re-running per coarsening step.
  // With a single interior level the refine is idempotent (deterministic given
  // fixed grandparents, which it does not change), so one pass is convergence —
  // skip the second no-op pass. Multiple interior levels can interact, so loop.
  const int numInterior = std::max(0, m_stack.numLevels() - 2);
  const int refineSweeps = (numInterior <= 1) ? std::min(1, maxSweeps) : maxSweeps;
  const double relStop = m_minRelTuneImprovement * startL;
  // Incremental sweeps. refineLayerWithinGrandparent(k) reads only layers k, k+1,
  // k+2 and is idempotent given fixed grandparents (units can't cross grandparent
  // boundaries), so an accepted refine(k) can only change the inputs of its
  // neighbours k-1 and k+1 — every other layer would deterministically re-derive
  // the same partition and revert. Track a dirty set and re-refine only layers a
  // neighbour touched last sweep: same fixpoint as re-sweeping all layers, but it
  // skips the costly no-op passes (notably the k==0 all-leaves re-partition) once
  // the hierarchy settles. (refine(k) never changes the level count, so the
  // interior-layer index set is stable across sweeps.)
  IdVector<char> dirty(static_cast<size_t>(numInterior), 1);
  // The leaf layer of a converged flat bottom is already at the two-level
  // fixpoint — re-deriving it from singletons within each grandparent only
  // re-finds it (see m_bottomConverged). Start it clean; an accepted refine of
  // the layer above marks it dirty again.
  if (m_bottomConverged && numInterior > 0)
    dirty[0] = 0;
  {
    // Score each stack version once while the sweeps run (see scoredStack).
    struct ScoreCacheScope {
      ColumnarHierarchy& h;
      explicit ScoreCacheScope(ColumnarHierarchy& hier) : h(hier)
      {
        h.m_scored[0].version = h.m_scored[1].version = 0;
        h.m_scoreCache = true;
        h.m_resweptContent.clear();
      }
      ~ScoreCacheScope() { h.m_scoreCache = false; }
    } scoreCacheScope(*this);
    for (int sweep = 0; sweep < refineSweeps; ++sweep) {
      pollInterrupt();
      const double beforeSweep = L;
      bool improved = false;
      const int top = m_stack.topLevel();
      IdVector<char> nextDirty(dirty.size(), 0);
      for (int k = 0; k + 2 <= top; ++k) {
        if (!dirty[k])
          continue;
        if (gatedStep(L, [&] { return refineLayerWithinGrandparent(k, sweep); })) {
          improved = true;
          if (k - 1 >= 0)
            nextDirty[k - 1] = 1;
          if (k + 1 + 2 <= top) // k+1 is a valid interior layer
            nextDirty[k + 1] = 1;
        }
      }
      if (!improved)
        break;
      // Diminishing-returns knee: stop once a whole sweep's gain drops below the
      // relative threshold (avoids grinding the last fraction of a percent, and the
      // extra no-improvement sweep that only detects full convergence).
      if (relStop > 0.0 && (beforeSweep - L) < relStop)
        break;
      dirty = std::move(nextDirty);
    }
  }
  if (L > abandonAboveL)
    return L;

  // Module coarsening: merge leaf modules (mergeLeafModulesWithinParents) and
  // regroup the top level (refineTopLayer), interleaved to convergence. Both
  // operate on the few modules (not the leaves), so this loop is cheap; iterating
  // lets a merge cross parents that a prior top-refine has regrouped. No-op for
  // the base objective (merge needs a correction; top-refine is gated).
  coarsenModules(L, maxSweeps, false, externalSeed);
  return L;
}

std::vector<std::pair<unsigned int, std::vector<unsigned int>>>
ColumnarHierarchy::toNodePaths(const std::vector<InfoNode*>& leafNodes) const
{
  std::vector<std::pair<unsigned int, std::vector<unsigned int>>> paths;
  const int nLeaves = m_stack.numLevels() == 0 ? 0 : m_stack.size(0);
  const int top = m_stack.topLevel(); // number of module levels
  paths.reserve(static_cast<std::size_t>(nLeaves));

  // A dissolved (ragged) result cannot be walked off the rectangular stack: emit
  // the per-leaf paths dissolveUnprofitableLevels produced (coarsest-first module
  // ids, already 1-based since the module-tree's root is 0), plus the leaf slot.
  if (!m_dissolvedPaths.empty()) {
    for (int i = 0; i < nLeaves; ++i) {
      std::vector<unsigned int> path;
      path.reserve(m_dissolvedPaths[i].size() + 1);
      path.assign(m_dissolvedPaths[i].begin(), m_dissolvedPaths[i].end());
      path.push_back(1); // leaf-rank slot (unused by initTree)
      paths.emplace_back(leafNodes[static_cast<std::size_t>(i)]->stateId, std::move(path));
    }
    return paths;
  }

  if (top < 1)
    return paths; // no module structure to materialize

  for (int i = 0; i < nLeaves; ++i) {
    // The modules of the leaf from the top one down, numbered from 1, and the leaf slot
    // last (unused by initTree). The assignments lead from the leaf up, so fill it from
    // the back.
    std::vector<unsigned int> path(static_cast<std::size_t>(top) + 1, 1);
    int u = i;
    for (int k = 0; k < top; ++k) {
      u = m_stack.parent(k, u);
      path[static_cast<std::size_t>(top - 1 - k)] = static_cast<unsigned int>(u) + 1;
    }
    paths.emplace_back(leafNodes[static_cast<std::size_t>(i)]->stateId, std::move(path));
  }
  return paths;
}

double ColumnarHierarchy::optimizeColumnar(unsigned int bottomBlockLimit, unsigned int sweepLimit)
{
  m_bottomConverged = false;
  // The up-merge aggressiveness selects which basin the build lands in, and the
  // best setting varies by network (like Infomap's multi-trial search). Refining
  // every setting to convergence would spend up to half the time on large, deep
  // networks on refinement that is then discarded.
  //
  // Instead, SCREEN cheaply: build each setting (no refinement) and compare the
  // post-build codelength, which empirically predicts the converged winner (the
  // up-merge choice fixes the basin; refinement only tunes within it). Then run
  // the interior-layer refinement to convergence on the winning build ONLY.
  //
  // The bottom two-level is IDENTICAL across strategies (superAggLimit only
  // shapes the up-build), so build the bottom ONCE and grow each strategy from
  // the shared bottom via buildHierarchyFromBottom.
  static const unsigned int kSuperAggSettings[] = { 0u, 1u };

  double flatEst = std::numeric_limits<double>::infinity();
  bool probeEscalated = false;
  IdVector<int> flatAggTop;
  int flatAggK = 0;
  if (m_flatFirstBottom) {
    // Flat-first trial (see setFlatFirstBottom): probe the flat basin with the
    // full aggregation only (module-level cost, no leaf fine-tune), and keep
    // the fine-blocks bottom from the same pass-1 (m_search.leafBlocks()) for the
    // regular screen below — no second leaf sweep. The expensive leaf-level
    // flat pipeline runs after the screen, only when the probe is competitive
    // or the probe's own regroup ladder escalated (below).
    flatEst = m_search.optimizeTwoLevel(0, false);
    probeEscalated = m_search.regroupEscalated();
    flatAggTop = m_search.leafTopModule();
    flatAggK = static_cast<int>(m_search.numTopModules());
  }
  // The bottom every strategy grows from: the fine blocks of the probe's pass 1
  // on a flat-first trial, else the two-level partition itself (buildBottom).
  IdVector<int> builtBottom;
  int bottomK = m_flatFirstBottom ? 0 : buildBottom(bottomBlockLimit, builtBottom);
  const IdVector<int>& bottom = m_flatFirstBottom ? m_search.leafBlocks() : builtBottom;
  if (m_flatFirstBottom) {
    bottomK = 0;
    for (int b : m_search.leafBlocks())
      if (b >= bottomK)
        bottomK = b + 1;
  }

  double bestBuildL = std::numeric_limits<double>::infinity();
  ColumnarStack best;
  bool bestBottomConverged = false;

  std::unique_ptr<ColumnarTwoLevel> firstSuper;
  for (unsigned int superAgg : kSuperAggSettings) {
    pollInterrupt();
    const double buildL = buildHierarchyFromBottom(bottom, bottomK, superAgg, &firstSuper);
    if (buildL < bestBuildL - kMinImprovement) {
      bestBuildL = buildL;
      best = m_stack;
      bestBottomConverged = false;
    }
  }

  firstSuper.reset();

  // Flat-first trial: complete the flat pipeline when the probe lands within
  // the margin, keep the flat stack as a candidate, and screen the up-builds
  // grown from the flat bottom as additional strategies.
  double flatL = std::numeric_limits<double>::infinity();
  ColumnarStack flatStack;
  if (m_flatFirstBottom) {
    // The regroup ladder escalating inside the probe is the detector's own
    // verdict that this trial sits in the group-hysteresis basin: the
    // greedy fixpoint is not the objective's optimum, and the fine-blocks
    // up-build is the same greedy machinery. There the probe is the wrong
    // instrument for the gate -- on om8 E100000 it undersells the completed
    // flat pipeline by 3.7% (7.257 against 7.000), because the correction-driven
    // merge/retune that completion runs is where this family's gain is -- so
    // complete regardless of the margin. With a quiet detector the margin
    // decides.
    std::swap(m_stack, best);
    offerBuildAsFlatStart(bestBuildL, flatEst, flatAggTop, flatAggK);
    std::swap(m_stack, best);
    const bool complete = probeEscalated || flatEst < bestBuildL * (1.0 + kFlatProbeMargin);
    if (complete) {
      flatL = completeFlatFromAggregation(std::move(flatAggTop), flatAggK);
      flatStack = m_stack;
      const int flatK = flatStack.size(1);
      for (unsigned int superAgg : kSuperAggSettings) {
        pollInterrupt();
        const double buildL = buildHierarchyFromBottom(flatStack.assign(0), flatK, superAgg, &firstSuper);
        if (buildL < bestBuildL - kMinImprovement) {
          bestBuildL = buildL;
          best = m_stack;
          bestBottomConverged = true;
        }
      }
    }
  }

  firstSuper.reset();

  // Restore the winning build and refine only it.
  m_stack = std::move(best);
  m_bottomConverged = bestBottomConverged;
  // A build that starts worse than one module is in the wrong basin; see
  // setAbandonDoomedBuild. A completed flat candidate (flatL finite) beats it
  // below anyway, so the abandoned build never reaches the caller in that case.
  const bool doomed = m_abandonDoomedBuild && bestBuildL > oneLevelCodelength();
  const double abandonAboveL = m_abandonUnrecoveredBuild ? oneLevelCodelength() : std::numeric_limits<double>::infinity();
  double bestL = doomed ? bestBuildL : refineHierarchy(bestBuildL, sweepLimit, abandonAboveL);
  // An abandoned build stays abandoned: the flat-first trial next to it prices
  // the same step on its own build (offerBuildAsFlatStart). Tuning the abandoned
  // builds as well costs up to 57% more time on `-N10` runs of the overlapping
  // memory networks for no change in bits.
  if (!doomed)
    removeUnprofitableLeafLevelsAndTune(bestL);
  // Flat-first trial: the super-build may not pay for itself — keep the flat
  // two-level stack when it beats the refined hierarchy.
  if (flatL < bestL - kMinImprovement) {
    m_stack = std::move(flatStack);
    bestL = flatL;
  }
  return bestL;
}

double ColumnarHierarchy::scoreStack(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  const StackTerms terms = buildStackTerms(stack, m_search.exitNetworkFlow());
  if (breakdown != nullptr)
    prepareBreakdown(terms, *breakdown);
  const double base = m_nonRedundant ? scoreStackLhat(terms, breakdown) : scoreStackBase(terms, breakdown);
  return base + objectiveCorrection(stack, breakdown);
}

double ColumnarHierarchy::dissolveUnprofitableLevels(bool gainOnly)
{
  using infomath::plogp;
  clearDissolvedPaths();

  const int top = m_stack.topLevel(); // number of module levels
  if (top < 1)
    return 0.0; // no module structure at all: nothing to score, nothing to dissolve
  // The stack's own codelength and per-module decomposition on the active objective.
  // The total is what the gains are taken off; the level-1 entries are the kept leaf
  // modules' stamps, which the pass never changes.
  StackBreakdown breakdown;
  const double startL = gainOnly ? 0.0 : codelengthBreakdownFromStack(breakdown);
  if (top < 2)
    return startL; // no module-of-modules to dissolve (two-level or flat)

  // The |K - K_pref| bias prices the number of top modules, which a local per-node
  // gain cannot see; dissolving a lower module leaves that number alone, so the
  // bias only keeps the top modules out of the pass. Every other correction
  // adds only a per-internal-codebook gain (the entropy bias; zero for the rest),
  // because dissolve moves module-of-modules terms only and each correction's own
  // cost lives on the leaf modules it never touches.
  bool keepTopModules = false;
  double corrGainPerNode = 0.0;
  for (const auto& c : corrections()) {
    keepTopModules = keepTopModules || c->keepsTopModules();
    corrGainPerNode += c->dissolveGainPerInternalNode();
  }

  const StackTerms t = buildStackTerms(m_stack, m_search.exitNetworkFlow());

  // Module-tree over root (id 0) + every module (id offset[k] + m). A leaf module
  // (k == 1) is a leaf of THIS tree; only modules-of-modules (k >= 2) and the root
  // are parents, and only modules-of-modules are dissolve candidates. Lifting a
  // module's children into its parent keeps every child a module, so it never
  // makes a module mix leaf nodes with sub-modules — it only makes the tree
  // ragged, which is the whole point.
  //
  // The OO pass has one more candidate, a leaf module that is its parent's only
  // child (the parent then becomes the leaf module). It is not needed here: that
  // parent p is a module-of-modules with the same node set as its child, so
  // dissolving p into ITS parent produces the identical tree for the identical gain
  // (p's own term; the grandparent's term is unchanged because the child's enter is
  // p's), and p is already a candidate. The single-child parents a dissolved tree
  // still holds (web-NotreDame: 1183 above a leaf module, 157 above a module) are
  // zero-exit chains, whose term -- and so gain -- is 0.
  IdVector<int> offset(top + 2, 0);
  offset[1] = 1; // root is id 0
  for (int k = 1; k <= top; ++k)
    offset[k + 1] = offset[k] + t.level(k).n;
  const int N = offset[top + 1];

  IdVector<int> parent(N, -1);
  IdVector<double> nodeEnter(N, 0.0), nodeExit(N, 0.0);
  // A child that dissolves stays in its parent's list, marked as not alive: taking it out
  // reads the whole list, which is quadratic for a root with very many children. The
  // number of live children is kept beside the list.
  IdVector<IdVector<int>> children(N);
  IdVector<int> numChildren(N, 0);
  IdVector<char> alive(N, 1);
  // Per parent, running sums over its CURRENT children. The module-of-modules term
  // is plogp(exit + sumEnter) - sumPlogpEnter - plogp(exit), so with these a term,
  // a gain and an applied dissolve are all O(1). Re-deriving them from the child
  // list made one gain O(degree) and one dissolve O(degree^2) -- the pass was 30% of
  // an om4 -d -N1 run (302 of 999 samples) and 0.19 s of web-NotreDame -d -N1.
  IdVector<double> sumEnter(N, 0.0), sumPlogpEnter(N, 0.0);

  // The root's exit stays 0: the base index term never reads it (scoreStackBase),
  // and this pass prices exactly the base module-of-modules terms.
  for (int k = 1; k <= top; ++k) {
    const int n = t.level(k).n;
    for (int m = 0; m < n; ++m) {
      const int id = offset[k] + m;
      nodeEnter[id] = t.enter(k, m);
      nodeExit[id] = t.exit(k, m);
      const int par = (k == top) ? 0 : offset[k + 1] + m_stack.parent(k, m);
      parent[id] = par;
      children[par].push_back(id);
      ++numChildren[par];
      sumEnter[par] += nodeEnter[id];
      sumPlogpEnter[par] += plogp(nodeEnter[id]);
    }
  }
  // Only a module-of-modules can dissolve: its children are modules (k >= 2).
  const int firstModuleOfModules = offset[2];
  const int endCandidates = keepTopModules ? offset[top] : N;

  // Base module-of-modules / root term of p over its current children.
  auto term = [&](int p) {
    const double ex = nodeExit[p];
    return plogp(ex + sumEnter[p]) - sumPlogpEnter[p] - plogp(ex);
  };
  // Whether m owns an exit codeword. It does not when it is its parent's only child
  // all the way up to the root, and the entropy bias then counts one free parameter
  // less for it (BiasedEntropyCorrection::hierarchicalCorrection: "every level of
  // size one"). Removing such an m saves nothing on that term -- its children keep
  // exactly the exit codewords they had -- so a flat per-node gain over-predicted
  // there. The one shape where it matters is a sole top module, whose base gain is 0
  // as well: the pass proposed a dissolve the true objective then rejected, at the
  // price of a materialization and a re-score.
  auto hasExitCodeword = [&](int m) {
    for (int u = m; u != 0; u = parent[u])
      if (numChildren[parent[u]] > 1)
        return true;
    return false;
  };
  // Gain from dissolving m into its parent p: p keeps its exit and its other
  // children but gains m's children in m's place, and m's own codebook is gone.
  auto dissolveGain = [&](int m) {
    const int p = parent[m];
    const double ex = nodeExit[p];
    const double after = plogp(ex + sumEnter[p] - nodeEnter[m] + sumEnter[m]) - (sumPlogpEnter[p] - plogp(nodeEnter[m]) + sumPlogpEnter[m]) - plogp(ex);
    const double corr = corrGainPerNode != 0.0 && hasExitCodeword(m) ? corrGainPerNode : 0.0;
    return term(p) + term(m) - after + corr;
  };

  const double kDissolveMinGain = 1e-10;
  struct Cand {
    double gain;
    unsigned int version;
    int node; // ties go to the lower id, so the result is deterministic
    bool operator<(const Cand& o) const noexcept { return gain < o.gain || (gain == o.gain && node > o.node); }
  };
  std::priority_queue<Cand> heap;
  IdVector<unsigned int> version(N, 0);
  auto offer = [&](int m) {
    ++version[m];
    if (m < firstModuleOfModules || m >= endCandidates) // only a module-of-modules can dissolve
      return;
    const double g = dissolveGain(m);
    if (g > kDissolveMinGain)
      heap.push({ g, version[m], m });
  };
  for (int id = firstModuleOfModules; id < N; ++id)
    offer(id);

  // A dissolve moves the gains of all its siblings, and pricing them all each time is
  // quadratic for a root with very many children. They only move down, though. Of the
  // parent, a gain reads the codeword use u = exit + sumEnter alone, through
  // plogp(u) - plogp(u + d), where d is what the module's children enter beyond what the
  // module does. All flow into a module also enters one of its children, so d >= 0: the
  // difference falls as u grows, and a dissolve makes u grow. A sibling's gain in the
  // heap is therefore an upper bound, and it is enough to price it again when it comes
  // first.
  double totalGain = 0.0;
  int numDissolved = 0;
  while (!heap.empty()) {
    pollInterrupt();
    const Cand c = heap.top();
    heap.pop();
    if (c.version != version[c.node] || !alive[c.node])
      continue;
    const int m = c.node;
    const Cand current { dissolveGain(m), c.version, m };
    if (current.gain <= kDissolveMinGain)
      continue;
    if (!heap.empty() && current < heap.top()) {
      heap.push(current);
      continue;
    }
    const int p = parent[m];
    // Apply: m's children become p's children; m dies. p's sums move with them.
    alive[m] = 0;
    sumEnter[p] += sumEnter[m] - nodeEnter[m];
    sumPlogpEnter[p] += sumPlogpEnter[m] - plogp(nodeEnter[m]);
    numChildren[p] += numChildren[m] - 1;
    IdVector<int> lifted;
    lifted.swap(children[m]);
    lifted.erase(std::remove_if(lifted.begin(), lifted.end(), [&](int ch) { return !alive[ch]; }), lifted.end());
    for (int ch : lifted)
      parent[ch] = p;
    children[p].insert(children[p].end(), lifted.begin(), lifted.end());
    totalGain += current.gain;
    ++numDissolved;
    m_dissolveOrder.push_back(m);
    // p has other children and the lifted modules another parent, so their gains can go up.
    offer(p);
    for (int ch : lifted)
      offer(ch);
  }

  if (numDissolved == 0 || gainOnly) {
    m_dissolveOrder.clear();
    return startL - totalGain;
  }

  // The kept nodes' stamps on the dissolved tree, for ColumnarSearch::liftDissolvedModules
  // to write onto the materialized tree without a re-score: leaf modules keep the
  // breakdown's level-1 entries (the pass never touches them); a kept module-of-modules
  // or the root gets the base term over its final child set plus each correction's
  // per-node share, exactly as the breakdown would charge them (entropy: a parameter
  // per child, one less without an exit codeword). Dissolved nodes are NaN.
  m_dissolveOffset = offset;
  m_dissolveTerm.assign(N, std::numeric_limits<double>::quiet_NaN());
  for (int m = 0; m < t.level(1).n; ++m)
    m_dissolveTerm[offset[1] + m] = breakdown.moduleTerm[1][m];
  auto nodeCharge = [&](int p, bool hasExit) {
    double charge = 0.0;
    for (const auto& c : corrections())
      charge += c->dissolveNodeCharge(numChildren[p], hasExit);
    return charge;
  };
  for (int id = firstModuleOfModules; id < N; ++id)
    if (alive[id])
      m_dissolveTerm[id] = term(id) + nodeCharge(id, hasExitCodeword(id));
  // A correction that keeps the top modules prices only what they decide, which the
  // pass left alone, so its root share carries over unchanged (the |K - K_pref|
  // penalty).
  double keptRootCharge = 0.0;
  if (keepTopModules) {
    const ColumnarStackView view = stackView(m_stack);
    for (const auto& c : corrections())
      if (c->keepsTopModules()) {
        StackBreakdown own;
        prepareBreakdown(t, own);
        c->hierarchicalCorrection(view, &own);
        keptRootCharge += own.rootTerm;
      }
  }
  m_dissolveTerm[0] = term(0) + nodeCharge(0, false) + keptRootCharge;

  // Emit one ragged module-path per leaf: its level-1 module, then up the current
  // parent chain to the root. Coarsest-first (root side first), root excluded. A
  // leaf module is never dissolved, and a dissolved module's children were
  // re-parented, so every chain runs through live nodes only.
  const int nLeaves = t.leaves.n;
  m_dissolvedPaths.assign(nLeaves, {});
  IdVector<int> chain;
  for (int i = 0; i < nLeaves; ++i) {
    chain.clear();
    for (int id = offset[1] + m_stack.leafModule(i); id != 0; id = parent[id])
      chain.push_back(id);
    m_dissolvedPaths[i].assign(chain.rbegin(), chain.rend());
  }
  // The dissolved tree's codelength, from this pass's own accounting. Exact for
  // every objective but L*: a dissolve moves base module-of-modules terms and the
  // entropy bias's free-parameter count, and nothing else -- every other correction
  // is a function of the leaf modules, which the pass never touches. L*'s
  // module-of-modules term is the non-redundant index codebook, which this pass does
  // not price, so under L* the value is an estimate and the caller re-scores the
  // materialized tree (ColumnarSearch::dissolve). The rectangular stack is
  // left untouched either way; toNodePaths emits the ragged paths while they stand.
  return startL - totalGain;
}

double ColumnarHierarchy::oneLevelCodelength() const
{
  // Score the all-in-one-module partition on THIS objective as a one-level stack
  // of its own: the corrections price whatever stack they are shown, so the
  // search's stack is never touched. The only real work is the single aggregate
  // over the leaf network.
  ColumnarStack oneModule;
  oneModule.bind(leaf0(), m_search.flow());
  oneModule.setFlat(IdVector<int>(nLeaves(), 0), 1);
  return scoreStack(oneModule);
}

double ColumnarHierarchy::objectiveCorrection(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  if (corrections().empty() || stack.numLevels() == 0)
    return 0.0;
  const ColumnarStackView view = stackView(stack);
  double sum = 0.0;
  if (!m_scoreCache || stack.numLevels() < 2) {
    for (const auto& correction : corrections())
      sum += correction->hierarchicalCorrection(view, breakdown);
    return sum;
  }
  // Inside refineHierarchy's sweeps: reuse what a leaf-partition-only correction
  // scored for the same leaf partition (see m_correctionScores).
  m_correctionScores.resize(corrections().size());
  for (std::size_t i = 0; i < corrections().size(); ++i) {
    const ColumnarCorrection& correction = *corrections()[i];
    if (!correction.readsLeafPartitionOnly()) {
      sum += correction.hierarchicalCorrection(view, breakdown);
      continue;
    }
    CorrectionScore& score = m_correctionScores[i];
    if (score.correction != &correction || score.leafVersion != stack.leafPartitionVersion() || (breakdown != nullptr && !score.charged)) {
      score.correction = &correction;
      score.leafVersion = stack.leafPartitionVersion();
      score.charged = breakdown != nullptr;
      if (score.charged) {
        StackBreakdown own;
        own.moduleTerm.resize(2);
        own.moduleTerm[1].assign(stack.size(1), 0.0);
        score.value = correction.hierarchicalCorrection(view, &own);
        score.level1 = std::move(own.moduleTerm[1]);
        score.root = own.rootTerm;
      } else {
        score.value = correction.hierarchicalCorrection(view, nullptr);
      }
    }
    sum += score.value;
    if (breakdown != nullptr) {
      std::transform(score.level1.begin(), score.level1.end(), breakdown->moduleTerm[1].begin(), breakdown->moduleTerm[1].begin(), std::plus<double>());
      breakdown->rootTerm += score.root;
    }
  }
  return sum;
}

} // namespace infomap
