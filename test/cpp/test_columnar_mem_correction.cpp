#include "TestUtils.h"
#include "core/ColumnarMapEquation.h"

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
    const double dA = a.moveDelta(leaf, dense.id(from), dense.id(to));
    const double dB = b.moveDelta(leaf, table.id(from), table.id(to));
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
  for (int from = numModules - 1; from >= 15; --from) {
    const int to = from % 15;
    const double dA = a.mergeDelta(dense.id(from), dense.id(to));
    const double dB = b.mergeDelta(table.id(from), table.id(to));
    REQUIRE(dA == dB);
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
    const double dA = a.moveDelta(unit, dense.id(from), dense.id(to));
    const double dB = b.moveDelta(unit, table.id(from), table.id(to));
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

} // namespace test
} // namespace infomap
