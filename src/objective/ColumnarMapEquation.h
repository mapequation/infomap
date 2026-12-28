/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNAR_MAP_EQUATION_H_
#define COLUMNAR_MAP_EQUATION_H_

// The map equation of the columnar search: the base one and the non-redundant one.
//
// The terms of a module and the change of a move are inline. They are the innermost
// arithmetic of the move loop, with millions of calls per trial, and the native build
// has no LTO. The codelength of a whole stack takes O(units) work and is in the .cpp.
//
// `infomap::columnar` rather than plain `infomap`: MapEquation.h already declares
// an `OldSideTerms` at namespace scope for the object-oriented objectives, and
// the two must not collide in a translation unit that sees both.

#include "../core/ColumnarStack.h"
#include "../utils/infomath.h"

#include <limits>

namespace infomap {
namespace columnar {

  // Taken off a lower bound of a codelength change (deltaCodelengthLowerBound), per bit of
  // what is added up: far above the rounding of the bound and of the exact change.
  constexpr double kBoundRounding = 1e-13;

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
  // the walk under that code's kernel, not the sum of its codebooks' ENTROPIES. The two differ because the non-redundant code is proper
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

  // ===================================================
  // The codelength of a stack
  // ===================================================

  /**
   * Per-node decomposition of the stack codelength, in stack coordinates.
   *
   * moduleTerm[k][m] is what module m at stack level k is charged (level 1 =
   * the leaf modules .. topLevel = the top modules); rootTerm is the root's own
   * charge. Slot moduleTerm[0] is the leaf level and stays empty: a leaf owns no
   * codebook. The entries sum to hierarchicalCodelengthFromStack().
   *
   * This exists so the reported decomposition comes from the SAME objective as
   * the reported total. The console "Levels" table and -o json modules[].codelength
   * read InfoNode::codelength, which the object-oriented objective fills in with the
   * base map equation, and under --non-redundant that is not what the total sums.
   */
  struct StackBreakdown {
    double rootTerm = 0.0;
    IdVector<IdVector<double>> moduleTerm;

    double total() const
    {
      double sum = rootTerm;
      for (const auto& level : moduleTerm)
        for (double term : level)
          sum += term;
      return sum;
    }
  };

  /**
   * Everything a stack scoring reads, resolved once per call.
   *
   * The objectives differ in how they combine these terms, not in which terms
   * they need — so this is the shared preamble that both scorers below consume,
   * rather than a branch inside one long function. `enter`/`exit` return the
   * levels' total boundary rates (recorded teleportation included, see
   * ColumnarLevel), so neither scorer has to know whether the flow model records
   * teleportation.
   */
  struct StackTerms {
    const ColumnarLevel& leaves; // level 0
    const ColumnarStack& stack; // levels 1..topLevel and the assignments
    int topLevel;
    // Flow leaving the (sub-)network: 0 for the whole closed network, the module's
    // exit flow for an in-context refine. L* charges the top modules' exit
    // codebooks against it; the base index term does not read it.
    double exitNetworkFlow;

    const ColumnarLevel& level(int k) const { return stack.level(k); }
    // assign(k): level k -> level k+1.
    const IdVector<int>& assign(int k) const { return stack.assign(k); }
    double enter(int k, int m) const { return level(k).enter[m]; }
    double exit(int k, int m) const { return level(k).exit[m]; }
  };

  // The levels, assignments and teleport-augmented boundary rates a stack scoring
  // reads, resolved once. The single source of truth for the recorded-teleportation
  // augmentation: every scorer goes through it, so no consumer can re-derive a
  // module's enter/exit differently.
  StackTerms buildStackTerms(const ColumnarStack& stack, double exitNetworkFlow);

  /**
   * Size `breakdown` to the stack and zero it, so a scorer can charge straight
   * into moduleTerm[level][module] without bounds checks.
   */
  void prepareBreakdown(const StackTerms& t, StackBreakdown& breakdown);

  /**
   * The base map equation over the stack: every internal node codes its children.
   *
   * Level-1 modules code their leaf children (module-of-leaf-nodes term), higher
   * levels code their module children (module-of-modules term), and the root codes
   * the top modules (the index term).
   */
  double scoreStackBase(const StackTerms& t, StackBreakdown* breakdown = nullptr);

  /**
   * The generative map equation Lhat* over the stack.
   *
   * What the non-redundant code COSTS on the walk -- the cross-entropy of the walk under
   * that code's kernel, not the entropy of its codebooks. The node-level terms are
   * above; the objective reads only module-level statistics, with the leaf-node
   * entropy H(p) folded into the level-1 charges:
   *  (1) a leaf module (level 1) charges its within codebook plus its leaves' own
   *      entropy -F_m;
   *  (2) every internal node (level 2..top) charges its children's leave-one-out
   *      index-book terms plus its own `exit' symbol and its descend-only arrival book;
   *  (3) the root is an internal node like any other, with the (sub-)network's
   *      exitNetworkFlow as both its enter and its exit rate — 0 for the whole closed
   *      network, where its own two terms vanish and only its children's index-book
   *      terms remain.
   *
   * A single-child internal node contributes exactly 0 (there D - enter_c == exit_p and
   * E == enter_p), so Lhat* is invariant to the pass-through levels
   * padToUniformDepth inserts: the three spellings of a bare top-level leaf
   * score alike without a special case.
   */
  double scoreStackLhat(const StackTerms& t, StackBreakdown* breakdown = nullptr);

} // namespace columnar
} // namespace infomap

#endif // COLUMNAR_MAP_EQUATION_H_
