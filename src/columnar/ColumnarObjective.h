/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNAR_OBJECTIVE_H_
#define COLUMNAR_OBJECTIVE_H_

// The columnar base map equation, as arithmetic: a module's terms and the
// per-candidate move delta, the non-redundant map equation's per-module codebook
// terms, and the calibration constants.
//
// A header, not a .cpp, on purpose. These kernels are the innermost arithmetic
// of the move loop — millions of calls per trial, and every logarithm that two
// candidates share is taken once — and the native build has no
// LTO, so a cross-translation-unit call here would cost real time. Defined
// inline, they inline into the move loop exactly as they did when they shared
// its file.
//
// `infomap::columnar` rather than plain `infomap`: MapEquation.h already declares
// an `OldSideTerms` at namespace scope for the object-oriented objectives, and
// the two must not collide in a translation unit that sees both. Consumers open
// this namespace with `using namespace columnar;` so call sites read unqualified.

#include "../utils/infomath.h"

#include <limits>

namespace infomap {
namespace columnar {

  // Codelength calibration constants, mirroring the Config defaults the OO core
  // uses (the columnar path is a measurement scaffold, not user-tunable).
  constexpr double kMinImprovement = 1e-10;
  constexpr double kMinSingleImprovement = 1e-16;
  constexpr unsigned int kCoreLoopLimit = 10;
  // Taken off a lower bound of a codelength change (deltaCodelengthLowerBound), per bit of
  // what is added up: far above the rounding of the bound and of the exact change.
  constexpr double kBoundRounding = 1e-13;

  // Moves priced ahead of the sweep (--inner-parallelization, ColumnarTwoLevel::moveLoopWith).
  // A round is sized so that at most about this share of its units has to be priced
  // again because a neighbour moved first. Between 0.06 and 0.25 the search time at
  // eight threads moves by a few percent.
  constexpr double kPriceAheadStaleShare = 0.125;
  // A round of fewer units is not worth starting a parallel region for.
  constexpr int kPriceAheadMinRound = 128;

  // Flat-first trials (#889): the cheap flat probe (full aggregation, no leaf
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

  // Deep repair's fresh split discovery (splitTopModules, #1081 / F57). A module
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
  // first buy 0.005-0.03%, so 1e-4 lets them run 4-7 times (F59).
  constexpr double kFreshYieldOneModule = 5e-4;
  // A two-level partition whose largest module holds at least this share of the
  // flow has collapsed. The regroup ladder judges it against structured rungs at a
  // granularity only the collapse is immune to, which matters where the collapse is
  // an attractor of the greedy search, as under recorded teleportation (#1042, see
  // optimizeTwoLevel).
  // A flow share, not a leaf share: on the sparse om E50000 networks the collapsed
  // module holds 99.9% of the flow while its crumbs keep many low-flow states.
  // F61 measured the collapsed winners at 0.966-0.975 and every other benchmark
  // winner at <= 0.23.
  constexpr double kCollapsedModuleFlowShare = 0.9;
  // ...and the best non-collapsed candidate is leaf-tuned against it only when
  // its block-granularity codelength is within this fraction of the tuned
  // collapsed winner. Measured over the 98 comparisons of the om family at
  // `-2d --regularized -N10`: every one the candidate won started 0.34-4.57%
  // behind, every one it lost 6.19-12.99% behind (om7 / om8 E100000 and om3-om6
  // E50000 lose all ten), so the bound skips exactly the tunes that cannot win.
  constexpr double kRunnerUpTuneGap = 0.05;
  // An aggregation pass that improves the codelength by less than this fraction
  // is the last one run (it is kept). The stalled passes re-sort a few units for
  // ~0.001% each; the productive ones buy 0.27% or more (om6_N256_E100k
  // `-2d --regularized`). Over the 148 benchmark searches without recorded
  // teleportation it changed one codelength, by -0.003% (#1042).
  constexpr double kAggregationStallGain = 1e-4;
  // Leaf sweeps that a rejected first candidate of the regroup ladder gets before it
  // is scored again (optimizeTwoLevel). They only have to show that it beats the best
  // partition so far; the fine-tune converges an accepted one. One sweep gives the
  // outcome of an unlimited number on the benchmark networks, at a fraction of the cost.
  constexpr unsigned int kRegroupLeafTuneSweeps = 1;
  // The share of a grandparent's units that a re-refine gets back as singletons
  // (buildPartialSeed). 1 would search from singletons, and 0 would only reproduce the
  // partition. The codelength is flat between 0.25 and 0.5 and gets worse above 0.6,
  // where too little is locked.
  constexpr double kPartialSeedRelease = 0.40;
  // A round of the winner's repair (split, leaf re-tune, merge) that improves the
  // codelength by less than this fraction is a stall: the repair's last round, or
  // its last before the corrections' targets are offered (deepRepairTwoLevelStack).
  // On the 400-journal network of #1460 the rounds after the last productive one
  // gain 1e-7 to 4e-6 of the codelength each and are a third of the instructions
  // of a `--regularized -N1` run (178.7G -> 122.2G, for +0.0003% in bits). At 1e-4
  // the repair of om2_N256_E50k `-2d --regularized` and om8_N256_E100k `-2d` ends
  // in another partition (-0.09% and +0.02% in bits).
  constexpr double kRepairStallGain = 1e-5;

  // A module's flow, enter flow and exit flow, with the three codelength terms they
  // give. The terms are kept, not computed per use: a move changes them for two
  // modules, while every unit linked to a module reads them.
  struct ModuleFlow {
    double flow = 0.0, enter = 0.0, exit = 0.0;
    double enterLogEnter = 0.0, exitLogExit = 0.0, flowLogFlow = 0.0;

    ModuleFlow() = default;
    ModuleFlow(double flow, double enter, double exit)
        : flow(flow), enter(enter), exit(exit) { updateTerms(); }
    void updateTerms()
    {
      using infomath::plogp;
      enterLogEnter = plogp(enter);
      exitLogExit = plogp(exit);
      flowLogFlow = plogp(exit + flow);
    }
    double codelength() const { return flowLogFlow - enterLogEnter - exitLogExit; }
  };

  // The terms of deltaCodelengthMovingNode for the module a unit leaves, as it is
  // without the unit: the same for every candidate, so computed once per visit.
  struct OldSideTerms {
    double plogpOldEnterAfter, plogpOldExitAfter, plogpOldEFAfter;
  };

  inline OldSideTerms hoistOldSide(double curEnter, double curExit, double curFlow, const ModuleFlow& old, double deltaOld)
  {
    using infomath::plogp;
    return { plogp(old.enter - curEnter + deltaOld), plogp(old.exit - curExit + deltaOld), plogp(old.exit + old.flow - curExit - curFlow + deltaOld) };
  }

  // Change in base codelength from moving a unit out of module `old` into module
  // `target`; deltaOld and deltaNew are the summed enter and exit flow between the
  // unit and the two. Four logarithms per candidate: the index term and the three of
  // the target as the move leaves it.
  inline double deltaCodelengthMovingNode(double enterFlow, double enterFlow_log_enterFlow, double curEnter, double curExit, double curFlow, const ModuleFlow& old, const OldSideTerms& o, const ModuleFlow& target, double deltaOld, double deltaNew)
  {
    using infomath::plogp;
    const double delta_enter = plogp(enterFlow + deltaOld - deltaNew) - enterFlow_log_enterFlow;
    const double delta_enter_log_enter = -old.enterLogEnter - target.enterLogEnter
        + o.plogpOldEnterAfter + plogp(target.enter + curEnter - deltaNew);
    const double delta_exit_log_exit = -old.exitLogExit - target.exitLogExit
        + o.plogpOldExitAfter + plogp(target.exit + curExit - deltaNew);
    const double delta_flow_log_flow = -old.flowLogFlow - target.flowLogFlow
        + o.plogpOldEFAfter + plogp(target.exit + target.flow + curExit + curFlow - deltaNew);

    return delta_enter - delta_enter_log_enter - delta_exit_log_exit + delta_flow_log_flow;
  }

  // At most deltaCodelengthMovingNode for the same move, save for rounding, without a
  // logarithm: it reads the terms the modules keep.
  inline double deltaCodelengthLowerBound(double enterFlow, double enterFlow_log_enterFlow, double curEnter, double curExit, double curFlow, double oldSideDelta, const ModuleFlow& target, double deltaOld, double deltaNew)
  {
    using infomath::plogpGrowthLowerBound;
    using infomath::plogpGrowthUpperBound;
    // The bounds divide by the flows, and do not hold for a flow that a move takes below
    // zero, as rounding can if the flow is about zero. Such a module, or an empty one, has
    // no bound.
    constexpr double smallestFlow = 1e-12;
    if (!(target.enter > smallestFlow && target.exit > smallestFlow && enterFlow > smallestFlow))
      return -std::numeric_limits<double>::infinity();
    const double enterGrowth = curEnter - deltaNew;
    const double exitGrowth = curExit - deltaNew;
    const double enterTerm = plogpGrowthUpperBound(target.enter, target.enterLogEnter, enterGrowth);
    const double exitTerm = target.enter == target.exit && enterGrowth == exitGrowth
        ? enterTerm
        : plogpGrowthUpperBound(target.exit, target.exitLogExit, exitGrowth);
    return oldSideDelta
        + plogpGrowthLowerBound(enterFlow, enterFlow_log_enterFlow, deltaOld - deltaNew)
        - enterTerm - exitTerm
        + plogpGrowthLowerBound(target.exit + target.flow, target.flowLogFlow, exitGrowth + curFlow);
  }

  // --- Generative map equation (Lhat*) per-node terms --------------------------
  // What the non-redundant code actually COSTS on the walk: the cross-entropy of
  // the walk under that code's kernel, as opposed to L* above, which sums the same
  // codebooks' ENTROPIES. The two differ because the non-redundant code is proper
  // but unmatched -- each codebook's model weights are not the frequencies the
  // stream puts through it -- so its entropy is not its price.
  //
  // Derived in the project's primer (Section 8.5 and Appendix A) and verified there
  // against the explicit hierarchical kernel to 9e-16; see
  // test/cpp/test_lhat_star_columnar.cpp for the fixtures this implementation is
  // pinned to. Two properties shape the code:
  //
  //  (1) Only module-level statistics survive. Every pairwise crossing rate cancels
  //      at every internal node, because all flow leaving a child either reaches a
  //      sibling or leaves the parent, and both are coded from the same leave-one-out
  //      index book. So a node's term reads only its own enter/exit rates and its
  //      children's.
  //  (2) The leaf-node entropy H(p) enters as one partition-independent constant
  //      (-sum_i plogp(p_i) = -sum_m F_m). It is folded into the leaf-module term
  //      here so each level-1 module's charge is self-contained, which is also what
  //      makes the per-module decomposition sum to the reported total.
  //
  // Both deletions apply at EVERY level: a node's index book excludes the child the
  // walker just left (normalizer D - qEnter_child), and a book opened on arrival from
  // outside cannot emit `exit' (normalizer E).

  // Level-1 (leaf) module: its within codebook plus its leaves' own entropy.
  // F is the module's sum_{leaf in module} plogp(leafFlow).
  //
  // The coefficient of lg Z is how often the within book is OPENED, which is not the
  // module's flow: the book names a node once per arrival from INSIDE the module, and
  // emits `exit' once per step leaving it. Arrivals from inside are (moduleFlow -
  // qEnter), since moduleFlow is the visit rate -- the IN-flow -- and qEnter of those
  // arrivals are handled by the enter book instead. So the book opens
  // (moduleFlow - qEnter) + qExit times.
  //
  // Writing moduleFlow there instead is correct exactly when qEnter == qExit, and the
  // condition for that is not stationarity: it is that the boundary rates account for
  // every step the visit rate counts. Counting a module's internal steps from the
  // inside gives moduleFlow - qExit and from the outside moduleFlow - qEnter, so the
  // two agree only if nothing the node flow counts is missing from the link flow.
  //
  // Undirected flow satisfies that, and recorded teleportation restores it by folding
  // the teleport flow into enter/exit. UNRECORDED teleportation does not: the teleport
  // steps are in the PageRank node flow and absent from the link flow. So -d,
  // outdirdir and undirdir all come apart, and rawdir never balanced to begin with.
  // The PageRank walk is perfectly stationary -- what fails is the recording.
  //
  // Measured either side of the fix, on a fixed two-module partition of
  // twotriangles_flow.net: -d 1.894664603626 -> 1.791821407552, rawdir (and outdirdir,
  // undirdir) 1.323448905791 -> 1.404184397997, undirected and -d
  // --recorded-teleportation unchanged. An earlier reading of this scoped it to rawdir
  // alone, which understated it by the whole ordinary directed path.
  inline double lhatLeafModule(double moduleFlow, double qEnter, double qExit, double F)
  {
    using infomath::log2;
    using infomath::plogp;
    const double Z = moduleFlow + qExit; // the within book's mass: the nodes plus `exit'
    double term = -F; // this module's share of H(p)
    if (Z < 1e-16)
      return term;
    term += (moduleFlow - qEnter + qExit) * log2(Z) - plogp(qExit);
    if (moduleFlow > 1e-16)
      term += qEnter * log2(moduleFlow); // the enter book names the node arrived at
    return term;
  }

  // One child's contribution to its parent's index book: the child's exit flow is coded
  // in a book normalized leave-one-out (D - qEnter_child), and the child's own name is
  // drawn at rate qEnter_child by whoever addresses it. D = qExit_parent +
  // sum_{c in children} qEnter_c is the full index-book mass.
  inline double lhatChildTerm(double qEnterChild, double qExitChild, double D)
  {
    using infomath::log2;
    using infomath::plogp;
    double term = -plogp(qEnterChild);
    const double Z = D - qEnterChild;
    if (Z > 1e-16)
      term += qExitChild * log2(Z);
    return term;
  }

  // An internal node's own two contributions: the `exit' symbol it draws from its index
  // book, and the descend-only book (mass E = sum_c qEnter_c) it opens for a walker
  // arriving from outside, which cannot leave again before landing.
  inline double lhatNodeTerm(double qEnterSelf, double qExitSelf, double E)
  {
    using infomath::log2;
    using infomath::plogp;
    double term = -plogp(qExitSelf);
    if (E > 1e-16)
      term += qEnterSelf * log2(E);
    return term;
  }

} // namespace columnar
} // namespace infomap

#endif // COLUMNAR_OBJECTIVE_H_
