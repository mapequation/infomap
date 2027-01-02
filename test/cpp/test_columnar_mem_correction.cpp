#include "TestUtils.h"
#include "core/IdVector.h"
#include "objective/columnar/ColumnarMapEquation.h"
#include "objective/columnar/MemCorrection.h"
#include "objective/columnar/MetaCorrection.h"
#include "objective/columnar/MoveCandidates.h"
#include "utils/infomath.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <random>

// MemCorrection keeps the flow of each physical node per module in a small hash table for each physical
// node (#1460). The tests compare it with a plain array of every module and physical node, both for
// module ids that lie close and for ids so far apart that they collide in the tables.

namespace infomap {
namespace test {

namespace {

  const int kNumPhys = 40;
  const int kStatesPerPhys = 25;
  const int kNumStates = kNumPhys * kStatesPerPhys;

  // Sparse physical ids, distinct flows, and every 17th state without flow (the
  // standard flow model leaves such states in a memory network).
  void makeStates(IdVector<int>& physical, IdVector<double>& flow)
  {
    double sum = 0.0;
    for (int i = 0; i < kNumStates; ++i) {
      physical.push_back(7 * (i % kNumPhys) + 3);
      flow.push_back(i % 17 == 0 ? 0.0 : 1.0 + (i % 29) * 0.25);
      sum += flow.back();
    }
    for (auto& f : flow)
      f /= sum;
  }

  // The same partition with module ids from 0, or spread over a wide range, so that the tables see
  // keys that collide and wrap.
  struct Form {
    int stride;
    int numModules;
    int id(int module) const { return module * stride; }
  };

  Form closeIds(int numModules)
  {
    return Form { 1, numModules };
  }

  Form spreadIds(int numModules)
  {
    const int stride = 3334;
    return Form { stride, numModules * stride };
  }

  IdVector<int> inForm(const IdVector<int>& module, const Form& form)
  {
    IdVector<int> out;
    for (int m : module)
      out.push_back(form.id(m));
    return out;
  }

  // The flow of each physical node in each module as a plain array, with the term worked out from it
  class PlainFlows {
  public:
    PlainFlows(const IdVector<int>& physical, const IdVector<double>& flow, const IdVector<int>& module, int numModules)
        : m_flow(numModules, IdVector<double>(kNumPhys, 0.0))
    {
      for (int i = 0; i < kNumStates; ++i)
        m_flow[module[i]][(physical[i] - 3) / 7] += flow[i];
      for (const double f : flow)
        m_ofStates += infomath::plogp(f);
    }

    double term() const
    {
      double sum = 0.0;
      for (const auto& inModule : m_flow)
        for (const double f : inModule)
          sum += infomath::plogp(f);
      return m_ofStates - sum;
    }

    // Moves flow of a physical node, and returns the change of the term
    double move(int physical, double flow, int from, int to)
    {
      double &inOld = m_flow[from][(physical - 3) / 7], &inNew = m_flow[to][(physical - 3) / 7];
      const double before = infomath::plogp(inOld) + (from == to ? 0.0 : infomath::plogp(inNew));
      inOld -= flow;
      if (inOld < 1e-15)
        inOld = 0.0;
      inNew += flow;
      return before - infomath::plogp(inOld) - (from == to ? 0.0 : infomath::plogp(inNew));
    }

    double merge(int from, int into)
    {
      double change = 0.0;
      for (int p = 0; p < kNumPhys; ++p)
        change += move(7 * p + 3, m_flow[from][p], from, into);
      return change;
    }

  private:
    IdVector<IdVector<double>> m_flow;
    double m_ofStates = 0.0;
  };

  constexpr double tolerance = 1e-13;

} // namespace

TEST_CASE("MemCorrection gives the move and merge deltas of a plain array of flows")
{
  IdVector<int> physical;
  IdVector<double> flow;
  makeStates(physical, flow);

  // 60 modules for 1000 states: every module holds most physical nodes, and the
  // moves below empty and refill (module, physical) entries all the time.
  const int numModules = 60;
  for (const Form& form : { closeIds(numModules), spreadIds(numModules) }) {
    std::mt19937 rng(1460);
    IdVector<int> module;
    for (int i = 0; i < kNumStates; ++i)
      module.push_back(static_cast<int>(rng() % numModules));

    MemCorrection mem(physical, flow);
    PlainFlows plain(physical, flow, module, numModules);
    double term = mem.initMoveLoop(inForm(module, form), form.numModules);
    CHECK(std::abs(term - plain.term()) < tolerance);

    for (int step = 0; step < 20000; ++step) {
      const int leaf = static_cast<int>(rng() % kNumStates);
      const int to = static_cast<int>(rng() % numModules);
      const int from = module[leaf];
      MemCorrection::VisitCache visit;
      const double delta = mem.moveDelta(leaf, form.id(from), form.id(to), visit);
      if (step % 3 == 0) { // a probe only, as the move loop makes many per accepted move
        PlainFlows probe = plain;
        REQUIRE(std::abs(delta - probe.move(physical[leaf], flow[leaf], from, to)) < tolerance);
        continue;
      }
      REQUIRE(std::abs(delta - plain.move(physical[leaf], flow[leaf], from, to)) < tolerance);
      mem.applyMove(leaf, form.id(from), form.id(to));
      module[leaf] = to;
      term += delta;
    }

    // Merge the modules pairwise down to 15.
    mem.prepareMerges(inForm(module, form), form.numModules);
    for (int from = numModules - 1; from >= 15; --from) {
      const int to = from % 15;
      const double delta = mem.mergeDelta(form.id(from), form.id(to));
      REQUIRE(std::abs(delta - plain.merge(from, to)) < tolerance);
      REQUIRE(mem.mergeDeltaLowerBound(form.id(from), form.id(to)) <= delta);
      mem.applyMerge(form.id(from), form.id(to));
      for (auto& m : module)
        if (m == from)
          m = to;
      term += delta;
    }
    CHECK(term == doctest::Approx(PlainFlows(physical, flow, module, numModules).term()).epsilon(1e-12));
  }
}

TEST_CASE("MemCorrection gives the unit move deltas of a plain array of flows")
{
  IdVector<int> physical;
  IdVector<double> flow;
  makeStates(physical, flow);

  // 125 units of 8 states (each holding several physical nodes) in 20 modules.
  const int numUnits = kNumStates / 8;
  const int numModules = 20;
  IdVector<int> leafToUnit;
  for (int i = 0; i < kNumStates; ++i)
    leafToUnit.push_back((i * 13) % numUnits);

  for (const Form& form : { closeIds(numModules), spreadIds(numModules) }) {
    std::mt19937 rng(808);
    IdVector<int> module;
    for (int u = 0; u < numUnits; ++u)
      module.push_back(static_cast<int>(rng() % numModules));
    const auto ofLeaves = [&] {
      IdVector<int> leafModule;
      for (const int unit : leafToUnit)
        leafModule.push_back(module[unit]);
      return leafModule;
    };

    MemCorrection mem(physical, flow);
    mem.setUnits(leafToUnit, numUnits);
    PlainFlows plain(physical, flow, ofLeaves(), numModules);
    double term = mem.initMoveLoop(inForm(module, form), form.numModules);
    CHECK(std::abs(term - plain.term()) < tolerance);

    for (int step = 0; step < 5000; ++step) {
      const int unit = static_cast<int>(rng() % numUnits);
      const int to = static_cast<int>(rng() % numModules);
      const int from = module[unit];
      double expected = 0.0;
      for (int leaf = 0; leaf < kNumStates; ++leaf)
        if (leafToUnit[leaf] == unit)
          expected += plain.move(physical[leaf], flow[leaf], from, to);
      MemCorrection::VisitCache visit;
      const double delta = mem.moveDelta(unit, form.id(from), form.id(to), visit);
      REQUIRE(std::abs(delta - expected) < tolerance);
      mem.applyMove(unit, form.id(from), form.id(to));
      module[unit] = to;
      term += delta;
    }
    CHECK(term == doctest::Approx(PlainFlows(physical, flow, ofLeaves(), numModules).term()).epsilon(1e-12));
  }
}

TEST_CASE("MemCorrection prices all candidates of a visit as it prices them one by one")
{
  IdVector<int> physical;
  IdVector<double> flow;
  makeStates(physical, flow);

  const int numModules = 60;
  for (const Form& form : { closeIds(numModules), spreadIds(numModules) }) {
    std::mt19937 rng(1611);
    IdVector<int> module;
    for (int i = 0; i < kNumStates; ++i)
      module.push_back(form.id(static_cast<int>(rng() % numModules)));

    MemCorrection mem(physical, flow);
    mem.initMoveLoop(module, form.numModules);
    infomap::MoveCandidates candidates;
    candidates.fit(form.numModules);
    IdVector<double> deltas(numModules + 1);

    for (int step = 0; step < 3000; ++step) {
      const int leaf = static_cast<int>(rng() % kNumStates);
      const int from = module[static_cast<std::size_t>(leaf)];
      // From fewer candidates than the physical node has states to more
      const std::size_t numCandidates = 1 + rng() % numModules;
      candidates.start(numCandidates);
      for (std::size_t i = 0; i < numCandidates; ++i)
        candidates.linked(form.id(static_cast<int>(rng() % numModules)));
      candidates.finishLinked();
      candidates.add(from);

      MemCorrection::VisitCache visit;
      mem.moveDeltas(leaf, from, candidates, module, visit, deltas.data());
      for (std::size_t i = 0; i < candidates.list().size(); ++i) {
        const int to = candidates.list()[i].module;
        MemCorrection::VisitCache single;
        if (to != from)
          REQUIRE(deltas[i] == mem.moveDelta(leaf, from, to, single));
      }
      const int to = candidates.list().front().module;
      mem.applyMove(leaf, from, to);
      module[static_cast<std::size_t>(leaf)] = to;
    }
  }
}

TEST_CASE("MemCorrection prices all candidates of a unit's visit as it prices them one by one")
{
  IdVector<int> physical;
  IdVector<double> flow;
  makeStates(physical, flow);

  const int numUnits = kNumStates / 8;
  IdVector<int> leafToUnit;
  for (int i = 0; i < kNumStates; ++i)
    leafToUnit.push_back((i * 13) % numUnits);

  const int numModules = 60;
  for (const Form& form : { closeIds(numModules), spreadIds(numModules) }) {
    std::mt19937 rng(1611);
    IdVector<int> module;
    for (int u = 0; u < numUnits; ++u)
      module.push_back(form.id(static_cast<int>(rng() % numModules)));

    MemCorrection mem(physical, flow);
    mem.setUnits(leafToUnit, numUnits);
    mem.initMoveLoop(module, form.numModules);
    infomap::MoveCandidates candidates;
    candidates.fit(form.numModules);
    IdVector<double> deltas(numModules + 1);

    for (int step = 0; step < 3000; ++step) {
      const int unit = static_cast<int>(rng() % numUnits);
      const int from = module[static_cast<std::size_t>(unit)];
      // From few candidates (one lookup each) to many (a walk of the tables)
      const std::size_t numCandidates = 1 + rng() % numModules;
      candidates.start(numCandidates);
      for (std::size_t i = 0; i < numCandidates; ++i)
        candidates.linked(form.id(static_cast<int>(rng() % numModules)));
      candidates.finishLinked();
      candidates.add(from);

      MemCorrection::VisitCache visit;
      mem.moveDeltas(unit, from, candidates, module, visit, deltas.data());
      for (std::size_t i = 0; i < candidates.list().size(); ++i) {
        const int to = candidates.list()[i].module;
        MemCorrection::VisitCache single;
        if (to != from)
          REQUIRE(std::abs(deltas[i] - mem.moveDelta(unit, from, to, single)) < 1e-14);
      }
      const int to = candidates.list().front().module;
      mem.applyMove(unit, from, to);
      module[static_cast<std::size_t>(unit)] = to;
    }
  }
}

TEST_CASE("The lower bound of a metadata merge lies below the change")
{
  std::mt19937 rng(808);
  IdVector<int> category, module;
  IdVector<double> weight;
  for (int i = 0; i < 600; ++i) {
    category.push_back(static_cast<int>(rng() % 5));
    weight.push_back((1.0 + rng() % 7) / 2400.0);
    module.push_back(static_cast<int>(rng() % 60));
  }
  MetaCorrection meta(category, weight, 1.5);
  meta.initMoveLoop(module, 60);
  for (int from = 59; from > 0; --from) {
    for (int to = 0; to < from; ++to)
      REQUIRE(meta.mergeDeltaLowerBound(from, to) <= meta.mergeDelta(from, to));
    meta.applyMerge(from, static_cast<int>(rng() % from));
  }
}

TEST_CASE("MoveCandidates sums the links per module and forgets them at the next visit")
{
  infomap::MoveCandidates candidates;
  candidates.fit(10);
  for (int visit = 0; visit < 2; ++visit) {
    candidates.start(4);
    candidates.linked(7).exit += 1.0;
    candidates.linked(3).exit += 2.0;
    candidates.linked(7).enter += 4.0;
    candidates.linked(7).exit += 8.0;
    candidates.finishLinked();
    candidates.add(3); // there already
    candidates.add(5);
    REQUIRE(candidates.list().size() == 3);
    CHECK(candidates.list()[0].module == 7);
    CHECK(candidates.list()[0].exit == 9.0);
    CHECK(candidates.list()[0].enter == 4.0);
    CHECK(candidates.list()[1].module == 3);
    CHECK(candidates.list()[1].exit == 2.0);
    CHECK(candidates.list()[2].module == 5);
    CHECK(candidates.find(5) == 2);
    CHECK(candidates.find(0) == -1);
  }
}

TEST_CASE("The lower bound of a move's codelength change lies below the change")
{
  std::mt19937 rng(1619);
  std::uniform_real_distribution<double> uniform(0.0, 1.0);
  int close = 0;
  for (int i = 0; i < 100000; ++i) {
    // From units much smaller than the modules to units of their size
    const double scale = std::pow(10.0, -5.0 * uniform(rng));
    const double flow = 0.01 * scale * uniform(rng);
    const FlowRates unit { flow, flow * uniform(rng), flow * uniform(rng) };
    const ModuleFlow old({ unit.flow + 0.01 * uniform(rng), unit.enter + 0.005 * uniform(rng), unit.exit + 0.005 * uniform(rng) });
    const ModuleFlow target({ 0.01 * uniform(rng), 0.005 * uniform(rng), 0.005 * uniform(rng) });
    const double most = std::min(unit.enter, unit.exit);
    const LeavingUnit leaving(unit, old, most * uniform(rng));
    const double between = std::min({ most * uniform(rng), target.enter, target.exit });
    const IndexFlow index(old.enter + target.enter + uniform(rng));

    const double exact = changeIfMoved(index, leaving, target, between);
    const double bound = lowerBoundIfMoved(index, leaving, leaving.moduleChange(), target, between);
    REQUIRE(bound <= exact + 0.1 * boundRounding);
    close += exact - bound < 1e-3 * std::abs(exact) + 1e-12;
  }
  CHECK(close > 50000); // a bound that turns nothing down would pass the first check
}

TEST_CASE("MemCorrection proposes the module that holds most of a state's physical node")
{
  IdVector<int> physical;
  IdVector<double> flow;
  makeStates(physical, flow);

  // The flow of `p` in each module.
  auto heldBy = [&](const IdVector<int>& module, int numModules, int p) {
    IdVector<double> held(numModules, 0.0);
    for (int i = 0; i < kNumStates; ++i)
      if (physical[i] == p)
        held[static_cast<std::size_t>(module[i])] += flow[i];
    return held;
  };

  const int numModules = 30;
  for (const Form& form : { closeIds(numModules), spreadIds(numModules) }) {
    std::mt19937 rng(7);
    IdVector<int> module(kNumStates);
    for (int i = 0; i < kNumStates; ++i)
      module[i] = static_cast<int>(rng() % numModules);

    MemCorrection mem(physical, flow);
    IdVector<int> inLoop = inForm(module, form);
    mem.initMoveLoop(inLoop, form.numModules);

    // Every state is offered its physical node's main module, at the start and
    // after any moves: into it, out of it, and until another module holds more.
    // Modules can hold the same flow of a node up to rounding (the correction adds
    // and subtracts as states move), so the test asks for a module that holds the
    // largest flow, not for a particular one of several.
    IdVector<int> proposed;
    auto check = [&] {
      for (int i = 0; i < kNumStates; ++i) {
        proposed.clear();
        mem.prepareMoveTargets(i, inLoop);
        mem.proposeMoveTargets(i, proposed);
        const IdVector<double> held = heldBy(module, numModules, physical[i]);
        const double largest = *std::max_element(held.begin(), held.end());
        if (largest == 0.0) {
          REQUIRE(proposed.empty());
        } else {
          REQUIRE(proposed.size() == 1);
          REQUIRE(proposed[0] % form.stride == 0);
          REQUIRE(held[static_cast<std::size_t>(proposed[0] / form.stride)] == doctest::Approx(largest).epsilon(1e-12));
        }
      }
    };
    check();
    for (int step = 0; step < 4000; ++step) {
      const int i = static_cast<int>(rng() % kNumStates);
      // Two moves in three empty the physical node's main module state by state.
      const IdVector<double> held = heldBy(module, numModules, physical[i]);
      const int main = static_cast<int>(std::max_element(held.begin(), held.end()) - held.begin());
      const int to = step % 3 != 0 && module[i] == main ? (main + 1) % numModules : static_cast<int>(rng() % numModules);
      if (to == module[i])
        continue;
      mem.applyMove(i, form.id(module[i]), form.id(to));
      module[i] = to;
      inLoop[i] = form.id(to);
      if (step % 50 == 0)
        check();
    }
    check();
  }
}

} // namespace test
} // namespace infomap
