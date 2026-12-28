#include "TestUtils.h"
#include "columnar/ColumnarMapEquation.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <random>
#include <vector>

// MemCorrection keeps the flow of each physical node per module in one of two
// forms, chosen by the size of the module-id range: a dense array, or one small
// table per physical node when the array would not fit (#1460). The two must be
// the same function: the same states and the same moves give the same deltas in
// both, and the deltas add up to the term computed from scratch.

namespace infomap {
namespace test {

namespace {

  const int kNumPhys = 40;
  const int kStatesPerPhys = 25;
  const int kNumStates = kNumPhys * kStatesPerPhys;

  // Sparse physical ids, distinct flows, and every 17th state without flow (the
  // standard flow model leaves such states in a memory network).
  void makeStates(std::vector<int>& physical, std::vector<double>& flow)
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

  // The same partition written in a module-id range that fits the dense form
  // (stride 1) and in one that does not: ids spread over the range, so the
  // per-physical tables see keys that collide and wrap.
  struct Form {
    int stride;
    int numModules;
    int id(int module) const { return module * stride; }
  };

  Form denseForm(int numModules)
  {
    return Form { 1, numModules };
  }

  Form tableForm(int numModules)
  {
    const double limit = MemCorrection::kDenseLookupLimit;
    const int stride = static_cast<int>(limit / kNumPhys / numModules) + 1;
    return Form { stride, numModules * stride };
  }

  std::vector<int> inForm(const std::vector<int>& module, const Form& form)
  {
    std::vector<int> out;
    for (int m : module)
      out.push_back(form.id(m));
    return out;
  }

} // namespace

TEST_CASE("MemCorrection gives the same move and merge deltas in the dense and the per-physical lookup")
{
  std::vector<int> physical;
  std::vector<double> flow;
  makeStates(physical, flow);

  // 60 modules for 1000 states: every module holds most physical nodes, and the
  // moves below empty and refill (module, physical) entries all the time.
  const int numModules = 60;
  const Form dense = denseForm(numModules);
  const Form table = tableForm(numModules);
  const double limit = MemCorrection::kDenseLookupLimit;
  REQUIRE(static_cast<double>(dense.numModules) * kNumPhys <= limit);
  REQUIRE(static_cast<double>(table.numModules) * kNumPhys > limit);

  std::mt19937 rng(1460);
  std::vector<int> module;
  for (int i = 0; i < kNumStates; ++i)
    module.push_back(static_cast<int>(rng() % numModules));

  MemCorrection a(physical, flow), b(physical, flow);
  double termA = a.initMoveLoop(inForm(module, dense), dense.numModules);
  double termB = b.initMoveLoop(inForm(module, table), table.numModules);
  CHECK(termA == termB);

  for (int step = 0; step < 20000; ++step) {
    const int leaf = static_cast<int>(rng() % kNumStates);
    const int to = static_cast<int>(rng() % numModules);
    const int from = module[static_cast<std::size_t>(leaf)];
    MemCorrection::VisitCache visitA, visitB;
    const double dA = a.moveDelta(leaf, dense.id(from), dense.id(to), visitA);
    const double dB = b.moveDelta(leaf, table.id(from), table.id(to), visitB);
    REQUIRE(dA == dB);
    if (step % 3 == 0)
      continue; // a probe only, as the move loop makes many per accepted move
    a.applyMove(leaf, dense.id(from), dense.id(to));
    b.applyMove(leaf, table.id(from), table.id(to));
    module[static_cast<std::size_t>(leaf)] = to;
    termA += dA;
    termB += dB;
  }

  // Merge the modules pairwise down to 15.
  a.prepareMerges(inForm(module, dense), dense.numModules);
  b.prepareMerges(inForm(module, table), table.numModules);
  for (int from = numModules - 1; from >= 15; --from) {
    const int to = from % 15;
    const double dA = a.mergeDelta(dense.id(from), dense.id(to));
    const double dB = b.mergeDelta(table.id(from), table.id(to));
    REQUIRE(dA == dB);
    REQUIRE(a.mergeDeltaLowerBound(dense.id(from), dense.id(to)) <= dA);
    a.applyMerge(dense.id(from), dense.id(to));
    b.applyMerge(table.id(from), table.id(to));
    for (auto& m : module)
      if (m == from)
        m = to;
    termA += dA;
    termB += dB;
  }

  MemCorrection scratch(physical, flow);
  const double term = scratch.initMoveLoop(inForm(module, dense), dense.numModules);
  CHECK(termA == doctest::Approx(term).epsilon(1e-12));
  CHECK(termB == doctest::Approx(term).epsilon(1e-12));
}

TEST_CASE("MemCorrection gives the same unit move deltas in the dense and the per-physical lookup")
{
  std::vector<int> physical;
  std::vector<double> flow;
  makeStates(physical, flow);

  // 125 units of 8 states (each holding several physical nodes) in 20 modules.
  const int numUnits = kNumStates / 8;
  const int numModules = 20;
  std::vector<int> leafToUnit;
  for (int i = 0; i < kNumStates; ++i)
    leafToUnit.push_back((i * 13) % numUnits);
  const Form dense = denseForm(numModules);
  const Form table = tableForm(numModules);

  std::mt19937 rng(808);
  std::vector<int> module;
  for (int u = 0; u < numUnits; ++u)
    module.push_back(static_cast<int>(rng() % numModules));

  MemCorrection a(physical, flow), b(physical, flow);
  a.setUnits(leafToUnit, numUnits);
  b.setUnits(leafToUnit, numUnits);
  double termA = a.initMoveLoop(inForm(module, dense), dense.numModules);
  double termB = b.initMoveLoop(inForm(module, table), table.numModules);
  CHECK(termA == termB);

  for (int step = 0; step < 5000; ++step) {
    const int unit = static_cast<int>(rng() % numUnits);
    const int to = static_cast<int>(rng() % numModules);
    const int from = module[static_cast<std::size_t>(unit)];
    MemCorrection::VisitCache visitA, visitB;
    const double dA = a.moveDelta(unit, dense.id(from), dense.id(to), visitA);
    const double dB = b.moveDelta(unit, table.id(from), table.id(to), visitB);
    REQUIRE(dA == dB);
    a.applyMove(unit, dense.id(from), dense.id(to));
    b.applyMove(unit, table.id(from), table.id(to));
    module[static_cast<std::size_t>(unit)] = to;
    termA += dA;
    termB += dB;
  }

  MemCorrection scratch(physical, flow);
  scratch.setUnits(leafToUnit, numUnits);
  const double term = scratch.initMoveLoop(inForm(module, dense), dense.numModules);
  CHECK(termA == doctest::Approx(term).epsilon(1e-12));
  CHECK(termB == doctest::Approx(term).epsilon(1e-12));
}

TEST_CASE("MemCorrection prices all candidates of a visit as it prices them one by one")
{
  std::vector<int> physical;
  std::vector<double> flow;
  makeStates(physical, flow);

  const int numModules = 60;
  for (const bool useDense : { true, false }) {
    const Form form = useDense ? denseForm(numModules) : tableForm(numModules);
    std::mt19937 rng(1611);
    std::vector<int> module;
    for (int i = 0; i < kNumStates; ++i)
      module.push_back(form.id(static_cast<int>(rng() % numModules)));

    MemCorrection mem(physical, flow);
    mem.initMoveLoop(module, form.numModules);
    infomap::columnar::MoveCandidates candidates;
    candidates.fit(form.numModules);
    std::vector<double> deltas(static_cast<std::size_t>(numModules) + 1);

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
      for (std::size_t i = 0; i < candidates.list.size(); ++i) {
        const int to = candidates.list[i].module;
        MemCorrection::VisitCache single;
        if (to != from)
          REQUIRE(deltas[i] == mem.moveDelta(leaf, from, to, single));
      }
      const int to = candidates.list.front().module;
      mem.applyMove(leaf, from, to);
      module[static_cast<std::size_t>(leaf)] = to;
    }
  }
}

TEST_CASE("MemCorrection prices all candidates of a unit's visit as it prices them one by one")
{
  std::vector<int> physical;
  std::vector<double> flow;
  makeStates(physical, flow);

  const int numUnits = kNumStates / 8;
  std::vector<int> leafToUnit;
  for (int i = 0; i < kNumStates; ++i)
    leafToUnit.push_back((i * 13) % numUnits);

  const int numModules = 60;
  for (const bool useDense : { true, false }) {
    const Form form = useDense ? denseForm(numModules) : tableForm(numModules);
    std::mt19937 rng(1611);
    std::vector<int> module;
    for (int u = 0; u < numUnits; ++u)
      module.push_back(form.id(static_cast<int>(rng() % numModules)));

    MemCorrection mem(physical, flow);
    mem.setUnits(leafToUnit, numUnits);
    mem.initMoveLoop(module, form.numModules);
    infomap::columnar::MoveCandidates candidates;
    candidates.fit(form.numModules);
    std::vector<double> deltas(static_cast<std::size_t>(numModules) + 1);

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
      for (std::size_t i = 0; i < candidates.list.size(); ++i) {
        const int to = candidates.list[i].module;
        MemCorrection::VisitCache single;
        if (to != from)
          REQUIRE(std::abs(deltas[i] - mem.moveDelta(unit, from, to, single)) < 1e-14);
      }
      const int to = candidates.list.front().module;
      mem.applyMove(unit, from, to);
      module[static_cast<std::size_t>(unit)] = to;
    }
  }
}

TEST_CASE("The lower bound of a metadata merge lies below the change")
{
  std::mt19937 rng(808);
  std::vector<int> category, module;
  std::vector<double> weight;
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
  infomap::columnar::MoveCandidates candidates;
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
    REQUIRE(candidates.list.size() == 3);
    CHECK(candidates.list[0].module == 7);
    CHECK(candidates.list[0].exit == 9.0);
    CHECK(candidates.list[0].enter == 4.0);
    CHECK(candidates.list[1].module == 3);
    CHECK(candidates.list[1].exit == 2.0);
    CHECK(candidates.list[2].module == 5);
    CHECK(candidates.slot[5] == 3);
    CHECK(candidates.slot[0] == 0);
  }
}

TEST_CASE("The lower bound of a move's codelength change lies below the change")
{
  using namespace columnar;
  std::mt19937 rng(1619);
  std::uniform_real_distribution<double> uniform(0.0, 1.0);
  int close = 0;
  for (int i = 0; i < 100000; ++i) {
    // From units much smaller than the modules to units of their size
    const double scale = std::pow(10.0, -5.0 * uniform(rng));
    const double curFlow = 0.01 * scale * uniform(rng);
    const double curEnter = curFlow * uniform(rng), curExit = curFlow * uniform(rng);
    const ModuleFlow old(curFlow + 0.01 * uniform(rng), curEnter + 0.005 * uniform(rng), curExit + 0.005 * uniform(rng));
    const ModuleFlow target(0.01 * uniform(rng), 0.005 * uniform(rng), 0.005 * uniform(rng));
    const double most = std::min(curEnter, curExit);
    const double deltaOld = most * uniform(rng);
    const double deltaNew = std::min({ most * uniform(rng), target.enter, target.exit });
    const double enterFlow = old.enter + target.enter + uniform(rng);
    const double enterFlow_log_enterFlow = infomap::infomath::plogp(enterFlow);
    const OldSideTerms oldSide = hoistOldSide(curEnter, curExit, curFlow, old, deltaOld);
    const double oldSideDelta = (old.enterLogEnter - oldSide.plogpOldEnterAfter) + (old.exitLogExit - oldSide.plogpOldExitAfter) - (old.flowLogFlow - oldSide.plogpOldEFAfter);

    const double exact = deltaCodelengthMovingNode(enterFlow, enterFlow_log_enterFlow, curEnter, curExit, curFlow, old, oldSide, target, deltaOld, deltaNew);
    const double bound = deltaCodelengthLowerBound(enterFlow, enterFlow_log_enterFlow, curEnter, curExit, curFlow, oldSideDelta, target, deltaOld, deltaNew);
    REQUIRE(bound <= exact + 0.1 * kBoundRounding);
    close += exact - bound < 1e-3 * std::abs(exact) + 1e-12;
  }
  CHECK(close > 50000); // a bound that turns nothing down would pass the first check
}

TEST_CASE("MemCorrection proposes the module that holds most of a state's physical node")
{
  std::vector<int> physical;
  std::vector<double> flow;
  makeStates(physical, flow);

  // The flow of `p` in each module.
  auto heldBy = [&](const std::vector<int>& module, int numModules, int p) {
    std::vector<double> held(static_cast<std::size_t>(numModules), 0.0);
    for (int i = 0; i < kNumStates; ++i)
      if (physical[i] == p)
        held[static_cast<std::size_t>(module[i])] += flow[i];
    return held;
  };

  for (const bool dense : { true, false }) {
    const int numModules = 30;
    const Form form = dense ? denseForm(numModules) : tableForm(numModules);
    std::mt19937 rng(7);
    std::vector<int> module(kNumStates);
    for (int i = 0; i < kNumStates; ++i)
      module[i] = static_cast<int>(rng() % numModules);

    MemCorrection mem(physical, flow);
    std::vector<int> inLoop = inForm(module, form);
    mem.initMoveLoop(inLoop, form.numModules);

    // Every state is offered its physical node's main module, at the start and
    // after any moves: into it, out of it, and until another module holds more.
    // Modules can hold the same flow of a node up to rounding (the correction adds
    // and subtracts as states move), so the test asks for a module that holds the
    // largest flow, not for a particular one of several.
    std::vector<int> proposed;
    auto check = [&] {
      for (int i = 0; i < kNumStates; ++i) {
        proposed.clear();
        mem.prepareMoveTargets(i, inLoop);
        mem.proposeMoveTargets(i, proposed);
        const std::vector<double> held = heldBy(module, numModules, physical[i]);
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
      const std::vector<double> held = heldBy(module, numModules, physical[i]);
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
