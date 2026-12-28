/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarMapEquation.h"

#include <algorithm>
#include <functional>
#include <numeric>

namespace infomap {
namespace columnar {

  namespace {

    // Charge `term` to module m at stack level k, when a breakdown was asked for.
    // Every `total +=` in the two scorers below is paired with one of these, on the
    // same expression, so the decomposition is the total rather than a re-derivation
    // of it.
    inline void charge(StackBreakdown* breakdown, int level, int module, double term)
    {
      if (breakdown != nullptr)
        breakdown->moduleTerm[level][module] += term;
    }

    inline void chargeRoot(StackBreakdown* breakdown, double term)
    {
      if (breakdown != nullptr)
        breakdown->rootTerm += term;
    }

  } // namespace

  StackTerms buildStackTerms(const ColumnarStack& stack, double exitNetworkFlow)
  {
    // Every module level is built by ColumnarBoundaryFlow::aggregate, so its
    // enter/exit are the exact total rates of the partition, independent of any
    // move loop's incremental state.
    return StackTerms { stack.level(0), stack, stack.topLevel(), exitNetworkFlow };
  }

  void prepareBreakdown(const StackTerms& t, StackBreakdown& breakdown)
  {
    breakdown.rootTerm = 0.0;
    breakdown.moduleTerm.assign(t.topLevel + 1, {});
    for (int k = 1; k <= t.topLevel; ++k)
      breakdown.moduleTerm[k].assign(t.level(k).n, 0.0);
  }

  double scoreStackBase(const StackTerms& t, StackBreakdown* breakdown)
  {
    using infomath::plogp;
    double total = 0.0;

    // Level-1 modules code their leaf children (module-of-leaf-nodes term).
    {
      const ColumnarLevel& L1 = t.level(1);
      const IdVector<int>& leafToL1 = t.assign(0);
      IdVector<double> T(L1.n);
      std::transform(L1.flow.begin(), L1.flow.end(), L1.exit.begin(), T.begin(), std::plus<double>());
      IdVector<double> acc(L1.n, 0.0);
      for (int i = 0; i < t.leaves.n; ++i) {
        const int m = leafToL1[i];
        if (T[m] >= 1e-16)
          acc[m] -= plogp(t.leaves.flow[i] / T[m]);
      }
      for (int m = 0; m < L1.n; ++m) {
        if (T[m] < 1e-16)
          continue;
        acc[m] -= plogp(t.exit(1, m) / T[m]);
        const double term = acc[m] * T[m];
        total += term;
        charge(breakdown, 1, m, term);
      }
    }

    // Higher module levels code their module children (module-of-modules term).
    for (int lvl = 2; lvl <= t.topLevel; ++lvl) {
      const ColumnarLevel& Lk = t.level(lvl);
      const ColumnarLevel& Lkm1 = t.level(lvl - 1);
      const IdVector<int>& childToParent = t.assign(lvl - 1);
      IdVector<double> sumEnter(Lk.n, 0.0), sumPlogpEnter(Lk.n, 0.0);
      for (int c = 0; c < Lkm1.n; ++c) {
        const int p = childToParent[c];
        const double ec = t.enter(lvl - 1, c);
        sumEnter[p] += ec;
        sumPlogpEnter[p] += plogp(ec);
      }
      for (int m = 0; m < Lk.n; ++m) {
        if (Lk.flow[m] < 1e-16)
          continue;
        const double ex = t.exit(lvl, m);
        const double totalUse = ex + sumEnter[m];
        const double term = plogp(totalUse) - sumPlogpEnter[m] - plogp(ex);
        total += term;
        charge(breakdown, lvl, m, term);
      }
    }

    // Root codes the topmost modules (exit of the whole network is 0).
    {
      double sumEnter = 0.0, sumPlogpEnter = 0.0;
      for (const double e : t.level(t.topLevel).enter) {
        sumEnter += e;
        sumPlogpEnter += plogp(e);
      }
      const double term = plogp(sumEnter) - sumPlogpEnter;
      total += term;
      chargeRoot(breakdown, term);
    }

    return total;
  }

  double scoreStackLhat(const StackTerms& t, StackBreakdown* breakdown)
  {
    using infomath::plogp;
    double total = 0.0;

    // (1) Level-1 leaf modules: within codebook + the leaves' own entropy.
    {
      const ColumnarLevel& L1 = t.level(1);
      const IdVector<int>& leafToL1 = t.assign(0);
      IdVector<double> F(L1.n, 0.0);
      for (int i = 0; i < t.leaves.n; ++i)
        F[leafToL1[i]] += plogp(t.leaves.flow[i]);
      for (int m = 0; m < L1.n; ++m) {
        const double term = lhatLeafModule(L1.flow[m], t.enter(1, m), t.exit(1, m), F[m]);
        total += term;
        charge(breakdown, 1, m, term);
      }
    }

    // (2) Internal nodes (level 2..top): the index book over their children, plus their
    // own exit symbol and arrival book. Both charges land on the parent: a node pays its
    // own books plus the index-book slots its children occupy in them.
    for (int k = 2; k <= t.topLevel; ++k) {
      const ColumnarLevel& Lk = t.level(k);
      const ColumnarLevel& Lkm1 = t.level(k - 1);
      const IdVector<int>& childToParent = t.assign(k - 1);
      IdVector<double> E(Lk.n, 0.0);
      for (int c = 0; c < Lkm1.n; ++c)
        E[childToParent[c]] += t.enter(k - 1, c);
      for (int c = 0; c < Lkm1.n; ++c) {
        const int p = childToParent[c];
        const double term = lhatChildTerm(t.enter(k - 1, c), t.exit(k - 1, c), t.exit(k, p) + E[p]);
        total += term;
        charge(breakdown, k, p, term);
      }
      for (int p = 0; p < Lk.n; ++p) {
        const double term = lhatNodeTerm(t.enter(k, p), t.exit(k, p), E[p]);
        total += term;
        charge(breakdown, k, p, term);
      }
    }

    // (3) The root, the same way: its enter and exit are both the (sub-)network's
    // exitNetworkFlow, so its own two terms vanish for the closed network.
    {
      const ColumnarLevel& Ltop = t.level(t.topLevel);
      const double E = std::accumulate(Ltop.enter.begin(), Ltop.enter.end(), 0.0);
      const double e = t.exitNetworkFlow; // 0 for the whole closed network
      for (int m = 0; m < Ltop.n; ++m) {
        const double term = lhatChildTerm(t.enter(t.topLevel, m), t.exit(t.topLevel, m), e + E);
        total += term;
        chargeRoot(breakdown, term);
      }
      const double self = lhatNodeTerm(e, e, E);
      total += self;
      chargeRoot(breakdown, self);
    }

    return total;
  }

} // namespace columnar
} // namespace infomap
