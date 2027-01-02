#include "vendor/doctest.h"

#include "core/MetaCollection.h"
#include "utils/infomath.h"

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <utility>
#include <vector>

using infomap::infomath::DoublePair;
using infomap::infomath::linlog;
using infomap::infomath::log2LowerBound;
using infomap::infomath::log2UpperBound;
using infomap::infomath::plogp;
using infomap::infomath::plogpGrowthLowerBound;
using infomap::infomath::plogpGrowthUpperBound;
using infomap::infomath::tsallisEntropyUniform;

namespace {

const std::vector<double> kValues = { 1, 2, 3, 5, 10, 64, 1000, 1e5 };

// Central difference is not usable across q = 1: the corrections are held
// constant above it, so the two sides are different expressions and a symmetric
// stencil would average them. One-sided slopes are what the smoothness claim is
// about.
double slopeFromLeft(double k, double q, double h = 1e-6)
{
  return (linlog(k, q) - linlog(k, q - h)) / h;
}

double slopeFromRight(double k, double q, double h = 1e-6)
{
  return (linlog(k, q + h) - linlog(k, q)) / h;
}

} // namespace

TEST_CASE("linlog reproduces its endpoints exactly [fast][core][utils]")
{
  for (double k : kValues) {
    CHECK(linlog(k, 0) == doctest::Approx(k).epsilon(1e-12));
    CHECK(linlog(k, 1) == doctest::Approx(std::log2(k)).epsilon(1e-12));
  }
}

TEST_CASE("linlog is smooth in q where the corrections stop varying [fast][core][utils]")
{
  // The corrections are frozen for q > 1, so the interpolation joins that branch
  // smoothly only if the shape variable has zero slope at q = 1. Without it the
  // derivative jumps and a damping sweep through 1 shows a kink.
  for (double k : { 2.0, 64.0, 1000.0 }) {
    CHECK(linlog(k, 1) == doctest::Approx(linlog(k, 1 + 1e-9)).epsilon(1e-9));
    CHECK(slopeFromLeft(k, 1) == doctest::Approx(slopeFromRight(k, 1)).epsilon(1e-4));
  }
}

TEST_CASE("linlog keeps the monotonicity the flow model relies on [fast][core][utils]")
{
  // Local Markov time is a ratio of scales, so the scale has to grow with the
  // local flow and damping has to shrink the spread rather than invert it.
  for (double q = 0; q <= 1.0001; q += 0.1) {
    for (std::size_t i = 1; i < kValues.size(); ++i) {
      CHECK(linlog(kValues[i], q) > linlog(kValues[i - 1], q));
    }
  }

  for (double k : { 2.0, 10.0, 1000.0 }) {
    double previous = linlog(k, 0);
    for (double q = 0.1; q <= 1.0001; q += 0.1) {
      const double current = linlog(k, q);
      CHECK(current <= previous + 1e-12);
      previous = current;
    }
  }
}

TEST_CASE("linlog leaves the Tsallis entropy uncorrected above q = 1 [fast][core][utils]")
{
  for (double k : kValues) {
    for (double q : { 1.5, 2.0, 4.0 }) {
      CHECK(linlog(k, q) == doctest::Approx(tsallisEntropyUniform(k, q)).epsilon(1e-12));
    }
  }
}

namespace {

infomap::MetaCollection metaCollection(std::initializer_list<std::pair<unsigned int, double>> entries)
{
  infomap::MetaCollection collection;
  for (const auto& entry : entries)
    collection.add(entry.first, entry.second);
  return collection;
}

std::vector<std::pair<unsigned int, double>> flows(const infomap::MetaCollection& collection)
{
  std::vector<std::pair<unsigned int, double>> out;
  for (const auto& entry : collection)
    out.emplace_back(entry.first, entry.second.flow);
  return out;
}

} // namespace

TEST_CASE("MetaCollection codes metadata together no shorter than apart [fast][core][utils]")
{
  // The search turns down moves on this (OldSideTerms::leastOwnDelta), so it must hold for
  // shared, new and mixed metadata.
  const auto module = metaCollection({ { 1, 0.2 }, { 2, 0.05 }, { 7, 0.1 } });
  for (const auto& joining : { metaCollection({ { 1, 0.1 } }), metaCollection({ { 3, 0.1 } }), metaCollection({ { 1, 1e-9 } }), metaCollection({ { 2, 0.3 }, { 5, 0.02 } }), metaCollection({ { 1, 0.4 }, { 2, 0.1 }, { 7, 0.2 } }) }) {
    CHECK(module.calculateEntropyWith(joining, 1) >= module.calculateEntropy() + joining.calculateEntropy() - 1e-15);
  }
}

TEST_CASE("MetaCollection scores an add or a remove without changing itself [fast][core][utils]")
{
  // #1134: scoring a move by adding the node's metadata and removing it again left a
  // rounding residue in the module's collection on every evaluation, and the metadata
  // term drifted down pass after pass. calculateEntropyWith must give exactly what
  // add()/remove() + calculateEntropy() gives, and leave the collection bit-identical.
  auto module = metaCollection({ { 1, 0.1 }, { 2, 0.2 }, { 2, 0.15 }, { 3, 0.3 } });
  const auto before = flows(module);
  const double entropyBefore = module.calculateEntropy();

  const auto joining = metaCollection({ { 2, 0.05 }, { 4, 0.07 } }); // 4 is new to the module
  auto added = module;
  added.add(joining);
  CHECK(module.calculateEntropyWith(joining, 1) == added.calculateEntropy());

  const auto leaving = metaCollection({ { 1, 0.1 }, { 2, 0.15 } }); // 1 empties, 2 keeps one member
  auto removed = module;
  removed.remove(leaving);
  CHECK(module.calculateEntropyWith(leaving, -1) == removed.calculateEntropy());

  for (int i = 0; i < 1000; ++i) {
    module.calculateEntropyWith(joining, 1);
    module.calculateEntropyWith(leaving, -1);
  }
  CHECK(flows(module) == before);
  CHECK(module.calculateEntropy() == entropyBefore);
}

TEST_CASE("The bounds of the growth of plogp enclose it [fast][core][utils]")
{
  for (double x : { 1e-100, 1e-9, 1e-3, 0.2, 1.0, 1.7 }) {
    // From emptying the flow to a hundred times it
    for (double u : { -1.0, -0.999, -0.5, -0.01, -1e-6, 0.0, 1e-6, 0.01, 0.5, 3.0, 100.0 }) {
      CAPTURE(x);
      CAPTURE(u);
      const double h = u * x;
      const double growth = plogp(x + h) - plogp(x);
      const double rounding = 1e-14 * (std::abs(plogp(x + h)) + std::abs(plogp(x)) + x);
      CHECK(plogpGrowthLowerBound(x, plogp(x), h) <= growth + rounding);
      CHECK(plogpGrowthUpperBound(x, plogp(x), h) >= growth - rounding);
      if (std::abs(u) <= 0.01) {
        CHECK(plogpGrowthLowerBound(x, plogp(x), h) == doctest::Approx(growth).epsilon(1e-6));
        CHECK(plogpGrowthUpperBound(x, plogp(x), h) == doctest::Approx(growth).epsilon(1e-6));
      }
    }
  }
}

TEST_CASE("The bounds of log2 from the bits of a number enclose it [fast][core][utils]")
{
  for (int exponent : { -300, -20, -1, 0, 1 }) {
    for (int step = 0; step < 64; ++step) {
      const double x = std::ldexp(1.0 + step / 64.0, exponent);
      CAPTURE(x);
      CHECK(log2LowerBound(x) <= std::log2(x));
      CHECK(log2UpperBound(x) >= std::log2(x));
      CHECK(log2UpperBound(x) - log2LowerBound(x) < 0.0861);
    }
  }
}

TEST_CASE("The bounds of two growths at once are those of each [fast][core][utils]")
{
  const DoublePair x { 0.2, 1e-3 };
  const DoublePair plogpX { plogp(0.2), plogp(1e-3) };
  const DoublePair h { -0.05, 0.03 };
  const DoublePair lower = plogpGrowthLowerBound<DoublePair>(x, plogpX, h);
  const DoublePair upper = plogpGrowthUpperBound<DoublePair>(x, plogpX, h);
  for (int i = 0; i < 2; ++i) {
    CHECK(lower[i] == doctest::Approx(plogpGrowthLowerBound<double>(x[i], plogpX[i], h[i])).epsilon(1e-12));
    CHECK(upper[i] == doctest::Approx(plogpGrowthUpperBound<double>(x[i], plogpX[i], h[i])).epsilon(1e-12));
  }
}
