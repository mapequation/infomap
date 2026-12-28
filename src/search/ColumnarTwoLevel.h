/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNAR_TWO_LEVEL_H_
#define COLUMNAR_TWO_LEVEL_H_

#include "../core/ColumnarBoundaryFlow.h"
#include "../core/ColumnarIds.h"
#include "../core/ColumnarLevel.h"
#include "../objective/ColumnarCorrections.h"
#include "../objective/ColumnarMapEquation.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace infomap {

class InfoNode;

namespace columnar {

  // The least gain that counts as an improvement. The default that Config has for the
  // object-oriented engine, whose options do not apply here.
  constexpr double kMinImprovement = 1e-10;

} // namespace columnar

/**
 * The search of the columnar engine: the problem (leaf network, flow model,
 * objective corrections), the move loop and the two-level search built on it.
 *
 * The two-level search started as a port of the object-oriented core loop
 * (InfomapOptimizer::optimizeActiveNetwork / tryMoveEachNodeIntoBestModule +
 * consolidateModules + findTopModulesRepeatedly) onto structure-of-arrays working
 * state; it has since grown its own regroup ladder, trajectory repair and pass-1
 * reuse. Not bit-identical to the OO path (independent RNG stream).
 *
 * Every sub-search of the hierarchy is one of these over a slice. The stacked
 * hierarchy and its operators live in ColumnarHierarchy, which owns a root
 * ColumnarTwoLevel as its problem and runs the move loop on any level through
 * moveUnits / moveLeaves.
 */
class ColumnarTwoLevel {
public:
  // One aggregation level's working state (units = leaves, then modules, ...).
  // Defined at namespace scope in ColumnarLevel.h so a header that only holds a
  // leaf level does not have to include this one.
  using Level = ColumnarLevel;

  // Add a composable objective correction (ownership transferred). No
  // corrections = base map equation. Corrections sum into the codelength.
  void addCorrection(std::unique_ptr<ColumnarCorrection> correction)
  {
    m_corrections.push_back(std::move(correction));
  }

  // What a search takes from the run it is part of, whatever its network and
  // objective. A sub-search gets its owner's (setRun(owner.run())).
  struct RunContext {
    std::function<void()> interrupt; // polled between sweeps; throws to unwind
    // Price moves ahead of the sweep, on several threads (--inner-parallelization,
    // see moveLoopWith). The switch selects the search and the thread count only its
    // speed: a run returns the same partition at any thread count.
    bool priceAhead = false;
    std::function<void(unsigned int)> teamSize; // called with the size of each OpenMP team
  };
  void setRun(RunContext run) { m_run = std::move(run); }
  const RunContext& run() const { return m_run; }

  int numLeaves() const { return m_nLeaves; }

  // Build the leaf level (flow, enter/exit, out+in CSR) from the leaf network.
  // recordedTeleport: the leaves' stored enter/exit are total rates, their own
  // teleport enter/exit included, and are kept as such (see ColumnarLevel).
  void buildFromLeaves(const std::vector<InfoNode*>& leafNodes, bool undirected, unsigned long seed, bool recordedTeleport = false);

  // Build the leaf level directly from columnar arrays (to feed the
  // enter-flow super-network, or a sub-network within a module, into a nested
  // optimizer). exitNetworkFlow is the flow leaving the (sub-)network — 0 for
  // the whole closed network, the module's exit flow for an in-context refine.
  // `flow` is the parent's whole flow model (undirected, teleport kind and its
  // GLOBAL totals), so sub-optimizers fold in the same teleport terms as the
  // parent (the level already carries the per-unit teleport sums); the totals
  // are the whole network's, NOT the sub-network's local sums.
  // Takes the level by value so a caller with a dead local can hand over its
  // storage (std::move) instead of paying a copy of the whole CSR.
  void buildFromLevel(Level level, const ColumnarBoundaryFlow& flow, unsigned long seed, double exitNetworkFlow = 0.0);

  // Same, but the leaf level stays owned by the caller and is only read through
  // (no copy). Used for the native columnar leaf input, which ColumnarRun builds
  // once from the network and reuses across trials: the leaf CSR is the single
  // largest allocation in a run, so each trial borrows it instead of duplicating
  // it. The caller MUST keep `level` alive, and unchanged, for this optimizer's
  // whole lifetime — the leaf level is immutable during a search.
  void buildFromBorrowedLevel(const Level& level, const ColumnarBoundaryFlow& flow, unsigned long seed, double exitNetworkFlow = 0.0);

  // Run repeated aggregation (Louvain-style) and return the two-level codelength
  // of the resulting leaves -> top-modules partition. maxAggPasses > 0 stops the
  // aggregation early (finer "building block" bottom); doFineTune toggles the
  // level-0 fine-tune-to-convergence.
  // pass1Seed (optional): start pass 1 from this unit->module assignment via
  // seedAssignment (singletons, then deterministic placement into the given
  // module) instead of from singletons, so the greedy move loop improves an
  // existing partition rather than re-deriving one. Used by the hierarchical
  // refinements' partial seeding (see buildPartialSeed).
  double optimizeTwoLevel(unsigned int maxAggPasses = 0, bool doFineTune = true, const IdVector<int>* pass1Seed = nullptr);
  // optimizeTwoLevel's fine-tune: re-optimize the leaves of m_leafTop to
  // convergence (or for as many passes as setFineTunePassLimit allows), seeded at it;
  // returns the tuned codelength (bestCodelength if no sweep improved on it).
  double fineTuneLeafTop(double bestCodelength);
  // Cap on the fine-tune's seeded passes; 0 (the default) runs to convergence.
  // The within-grandparent refine's re-sweeps run one pass.
  void setFineTunePassLimit(int passes) { m_fineTunePassLimit = passes; }
  // Share of the leaf flow in the largest module of a leaf -> module assignment.
  double largestModuleFlowShare(const IdVector<int>& leafModule, int numModules) const;

  // Pass-1 reuse. The lone trial of a -N1 hierarchical run keeps what its
  // leaf pass left (setKeepPass1State); when that trial collapses to one module,
  // ColumnarRun's rescue runs the two-level search on the SAME seed and
  // leaf network, whose pass 1 is that identical sweep, and adopts the kept state
  // instead of repeating it (adoptPass1State: only from a search on the same seed
  // and leaf count; returns whether it adopted). The next optimizeTwoLevel then
  // starts at the first aggregation pass, with the result of a fresh run.
  void setKeepPass1State(bool on) { m_keepPass1State = on; }

  bool adoptPass1State(ColumnarTwoLevel& from);

  // --- The move loop as a building block -------------------------------------
  // One run of this optimizer's move loop over an arbitrary level, seeded at a
  // unit -> module assignment: for search functions that re-sort units the
  // two-level search does not own, such as the pieces of a split or re-seeded
  // leaves. `level` becomes the active level (activeLevel()) until the next search
  // on this optimizer. `leafToUnit`, when given, is the leaf -> unit map of
  // `level`; the module-move-capable corrections then score the units through it
  // (setUnits) and are reset to leaves afterwards. Without it, the corrections stay
  // out of the loop. Returns the unit -> module assignment the loop settled on;
  // module ids are not compacted.
  const IdVector<int>& moveUnits(Level&& level, const IdVector<int>& seed, const IdVector<int>* leafToUnit);
  // The same on the leaf network itself, with every leaf-shaping correction in
  // the loop. With `proposeTargets`, each leaf is also offered the modules the
  // corrections propose for it (proposeMoveTargets).
  const IdVector<int>& moveLeaves(const IdVector<int>& seed, bool proposeTargets);
  // The level the last move loop ran on.
  const Level& activeLevel() const { return lvl(); }

  // --- The problem, for the search functions built on this optimizer ----------
  // ColumnarHierarchy reads its leaf network, flow model, objective and
  // configuration here: this optimizer is the problem's owner, and every
  // sub-search is a ColumnarTwoLevel of its own over a slice.
  const Level& leafLevel() const { return leaf0(); }
  const ColumnarBoundaryFlow& flow() const { return m_flow; }
  unsigned long seed() const { return m_seed; }
  double exitNetworkFlow() const { return m_exitNetworkFlow; }
  // The objective corrections. Mutable because the merge pass and the move loop
  // keep their incremental state in them.
  IdVector<std::unique_ptr<ColumnarCorrection>>& corrections() { return m_corrections; }
  const IdVector<std::unique_ptr<ColumnarCorrection>>& corrections() const { return m_corrections; }
  void pollInterrupt() const
  {
    if (m_run.interrupt)
      m_run.interrupt();
  }
  // The ROOT problem's leaf count, inherited by sub-optimizers so the regroup
  // arm's fraction-of-root gate is scale-free rather than an absolute cutoff.
  int rootLeaves() const { return m_rootLeaves; }
  void setRootLeaves(int n) { m_rootLeaves = n; }
  // The pass-1 building blocks of the last optimizeTwoLevel (leaf -> block).
  const IdVector<int>& leafBlocks() const { return m_leafBlocks; }

  // Whether this optimizer's regroup arm escalated to the full finest-granularity
  // ladder — the search's own pathology signal (a correction-driven group basin
  // the converged partition could not reach pairwise). The winner repair reads
  // it to decide whether a single-trial run pays for fresh split discovery.
  bool regroupEscalated() const { return m_regroupEscalated; }

  // Whether any attached correction tracks per-unit attributes in the module
  // moves (Mem/Meta, leafAttribute) — the gate for the regroup ladder, the
  // leaf-level split and the winner's deep repair; false on base networks and
  // under the count-only |K - K_pref| bias.
  bool hasAttributeCorrections() const
  {
    for (const auto& c : m_corrections)
      if (inMoveLoop(*c) && c->participatesInModuleMoves() && c->leafAttribute() != nullptr)
        return true;
    return false;
  }

  // Whether a correction of the leaf move loop proposes move targets beyond a
  // leaf's link neighbourhood (proposeMoveTargets).
  bool correctionsProposeTargets() const
  {
    for (const auto& c : m_corrections)
      if (inMoveLoop(*c) && c->proposesMoveTargets())
        return true;
    return false;
  }

  // Whether this search's partition is the top level of the answer (default). The
  // hierarchical search's bottom is not, and clears it so the corrections that
  // charge only the top modules (chargesTopLevelOnly) stay out of its move loops
  // and its score.
  void setTopLevelSearch(bool on) { m_topLevelSearch = on; }
  bool inMoveLoop(const ColumnarCorrection& c) const { return c.inMoveLoop(m_topLevelSearch); }

  unsigned int numTopModules() const { return m_numTopModules; }
  // Final leaf -> top-module assignment (compacted ids), one entry per leaf.
  const IdVector<int>& leafTopModule() const { return m_leafTop; }

  // Enable recorded-teleportation codebook terms (regularized flow). Must be set
  // before hierarchicalCodelengthFromStack; per-leaf teleport flow/weight come
  // from buildFromLeaves. No effect on the base/mem/meta objectives.
  void setRecordedTeleportation(bool on) { m_flow.setRecordedTeleport(on); }

private:
  // Move-loop machinery operating on the current level `m_lvl`.
  void initPartition();
  // Seed the partition of `m_lvl` at a given unit->module assignment (the shared
  // primitive behind fine/coarse/interior tuning), maintaining exact aggregates.
  void seedAssignment(const IdVector<int>& assign);
  // Recompute the running plogp terms + codelength from the module aggregates
  // (one O(K) pass).
  void rebuildRunningTerms();
  // Put one unit in a given module, updating the module aggregates but not the
  // running terms (seedAssignment rebuilds those).
  void placeUnit(int u, int newMod);
  // sweepCap > 0 caps the loop at that many sweeps instead of kCoreLoopLimit;
  // used by the regroup ladder's leaf-granularity candidate test, where the
  // point is to establish that a candidate wins, not to converge it.
  unsigned int moveLoop(unsigned int sweepCap = 0);
  // The move loop's body, compiled once per teleport kind: without recorded
  // teleportation the teleport flow between a unit and a module is identically
  // zero, so that instantiation carries no teleport code in the per-candidate
  // path, and the global and per-layer kinds each inline their own sums.
  // LinklessPartners: only a loop with a correction that steers the number of modules
  // offers units without links candidates, so no other loop carries
  // that code.
  template <ColumnarBoundaryFlow::TeleportKind Tele, bool LinklessPartners>
  unsigned int moveLoopWith(unsigned int sweepCap);
  // Build the next level from the current module assignment; returns unit count.
  int consolidateToNextLevel();

  // Flow model (undirected, recorded teleportation) and the aggregation /
  // slicing / teleport-term helpers built on it.
  ColumnarBoundaryFlow m_flow;
  unsigned long m_seed = 123;
  double m_exitNetworkFlow = 0.0; // flow leaving this (sub-)network; 0 if closed
  bool m_noEmptyTargets = false; // purify-only move loop: no empty-module candidates (regroup ladder polish)
  bool m_leafMoveLoop = false; // true while moveLoop units are leaves (corrections active)
  bool m_moduleCorrActive = false; // true while module-move-capable corrections participate in a module-level move loop
  bool m_seededPhase = false; // true when the move loop starts from an existing partition (fine-tune/refine)
  bool m_proposeTargets = false; // true in a leaf loop that also offers the corrections' targets (moveLeaves)
  bool m_topLevelSearch = true; // see setTopLevelSearch
  double m_lastCorrection = 0.0; // correction total of the last move loop's active corrections (0 if none)
  IdVector<std::unique_ptr<ColumnarCorrection>> m_corrections; // objective add-ons
  RunContext m_run;

  // What one thread writes while it prices a unit's moves (moveLoopWith).
  struct MoveScratch {
    columnar::MoveCandidates candidates;
    IdVector<double> deltas; // per candidate: the change of the codelength, or its bound
    IdVector<double> corrDeltas; // per correction and candidate: its moveDelta
    IdVector<int> proposed; // modules a correction adds (proposeMoveTargets)
    IdVector<ColumnarCorrection::VisitCache> visit; // per correction in the loop
    void fit(int numModules) { candidates.fit(numModules); }
    void startVisit(std::size_t numCorrections, std::size_t numLinks)
    {
      candidates.start(numLinks);
      startPricing(numCorrections);
    }
    void startPricing(std::size_t numCorrections)
    {
      if (numCorrections != 0)
        visit.assign(numCorrections, {});
    }
  };
  IdVector<MoveScratch> m_scratch; // one per thread, kept between move loops

  // --- The leaf network and the active level ---
  // Both are read-only for the whole search: nothing writes into a level's
  // columns after it is built (aggregation produces a *new* level). The leaf
  // level costs 24 B per link, so it exists exactly once per run and everything
  // that needs it points at it rather than copying it:
  //
  //   leaf0()  the immutable leaf network — m_leaf0Owned when this optimizer
  //            built it (buildFromLeaves / buildFromLevel), or the caller's
  //            level when it was borrowed (buildFromBorrowedLevel).
  //   lvl()    the level the move loop is currently working on — aliases the
  //            leaf network while the units are leaves, and m_lvlOwned once
  //            aggregation has produced module levels.
  //
  // Before this indirection each of these was a full copy of the leaf CSR, and a
  // trial held up to four of them at once (the caller's input, m_leaf0, m_lvl and
  // the stack's level 0, plus the saved-stack copies).
  Level m_leaf0Owned;
  const Level* m_leaf0Ptr = nullptr;
  Level m_lvlOwned;
  const Level* m_lvlPtr = nullptr;

  // Shared tail of the three build entries: point the leaf network at `leaf`
  // (owned or borrowed) and derive the per-leaf context from it.
  void initLeafContext(const Level* leaf, const ColumnarBoundaryFlow& flow, unsigned long seed, double exitNetworkFlow);

  const Level& leaf0() const { return *m_leaf0Ptr; }
  const Level& lvl() const { return *m_lvlPtr; }
  // Make the leaf network the active level (no copy).
  void activateLeafLevel() { m_lvlPtr = m_leaf0Ptr; }
  // Take ownership of a derived (aggregated / sub-) level as the active one.
  void activateOwnedLevel(Level&& level)
  {
    m_lvlOwned = std::move(level);
    m_lvlPtr = &m_lvlOwned;
  }
  // Copy a caller-owned level in as the active one; free when it is the leaf
  // network, which is aliased instead.
  void activateLevelCopy(const Level& level)
  {
    if (&level == m_leaf0Ptr) {
      activateLeafLevel();
      return;
    }
    m_lvlOwned = level;
    m_lvlPtr = &m_lvlOwned;
  }
  // Re-activate a level a previous activateLevelCopy already installed, without
  // copying it again. Valid only while m_lvlOwned still holds that level, i.e.
  // after an excursion that moved m_lvlPtr alone (activateLeafLevel).
  void reactivateLevelCopy(const Level& level)
  {
    if (&level == m_leaf0Ptr)
      activateLeafLevel();
    else
      m_lvlPtr = &m_lvlOwned;
  }

  IdVector<int> m_module; // unit -> module id
  IdVector<columnar::ModuleFlow> m_moduleFlow; // enter and exit are TOTAL rates
  // Supplies the recorded-teleport flow between a unit and a module, which a move
  // subtracts alongside the link flow.
  ColumnarBoundaryFlow::TeleportSums m_tele;
  IdVector<int> m_mMembers;
  IdVector<int> m_emptyModules;

  // Running base-map-equation terms for the current active level.
  double m_enterFlow = 0.0;
  double m_enter_log_enter = 0.0;
  double m_exit_log_exit = 0.0;
  double m_flow_log_flow = 0.0;
  double m_enterFlow_log_enterFlow = 0.0;
  double m_nodeFlow_log_nodeFlow = 0.0; // over the current level's units
  double m_codelength = 0.0;

  // Leaf-level bookkeeping across aggregation.
  int m_nLeaves = 0;
  IdVector<double> m_leafFlow;
  IdVector<int> m_leafTop; // leaf -> current top-unit id
  IdVector<int> m_leafBlocks; // leaf -> pass-1 building block (see splitTopModules)
  // What the leaf pass of optimizeTwoLevel left, before any aggregation: enough to
  // consolidate the next level exactly as the pass itself would (see adoptPass1State).
  struct Pass1State {
    IdVector<int> module;
    IdVector<columnar::ModuleFlow> moduleFlow;
    ColumnarBoundaryFlow::TeleportSums tele;
    IdVector<int> mMembers;
    double codelength = 0.0;
    bool topLevelSearch = true; // the sweep's m_topLevelSearch: it decides which corrections ran
  };
  bool m_keepPass1State = false;
  int m_fineTunePassLimit = 0; // see setFineTunePassLimit
  std::unique_ptr<Pass1State> m_pass1State; // kept by this search, for a later one to adopt
  std::unique_ptr<Pass1State> m_adoptedPass1; // adopted from another search; consumed by optimizeTwoLevel
  double m_leafNodeFlow_log_nodeFlow = 0.0; // over leaves, constant
  unsigned int m_numTopModules = 0;

  // Regroup arm state: whether this optimizer escalated to the full ladder
  // (see regroupEscalated), and the ROOT problem's leaf count — sub-optimizers
  // inherit it (see rootLeaves) so the arm's fraction-of-root gate is
  // scale-free rather than an absolute size cutoff.
  bool m_regroupEscalated = false;
  int m_rootLeaves = 0;
  IdVector<double> m_leafTeleFlow;
  IdVector<double> m_leafTeleWeight;
};

} // namespace infomap

#endif // COLUMNAR_TWO_LEVEL_H_
