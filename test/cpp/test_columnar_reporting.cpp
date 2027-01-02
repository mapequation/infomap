#include "Infomap.h"
#include "TestUtils.h"
#include "output/PerLevelCodelength.h"

#include <string>

namespace infomap {
namespace test {

namespace {

  // The table of codelengths per level in the summary sums InfoNode::codelength over each level. It has
  // to add up to the codelength of the run, so those have to come from the same objective, and all
  // ways to make a tree have to write them.
  void checkPerLevelTableSumsToCodelength(InfomapWrapper& im, const std::string& what)
  {
    double sum = 0.0;
    for (const auto& level : perLevelCodelength(im.root()))
      sum += level.codelength();
    INFO(what << ": per-level total=" << sum << " reported=" << im.codelength());
    CHECK(sum == doctest::Approx(im.codelength()).epsilon(1e-9));
    CHECK(sum > 0.0);
  }

  void runAndCheckPerLevelTable(const std::string& flags, const std::string& network)
  {
    InfomapWrapper im(defaultFlags(flags));
    im.readInputData(repoPath(network));
    im.run();
    checkPerLevelTableSumsToCodelength(im, flags + " on " + network);
  }

} // namespace

TEST_CASE("Reporting: the per-level table totals the reported codelength [fast][core][mapeq]")
{
  // Both engines, both objectives, and trees with two levels and more. initTree() makes a tree with two
  // levels in another way than a deeper one.
  for (const char* network : { "examples/networks/ninetriangles.net", "examples/networks/states.net" }) {
    for (const char* flags : { "",
                               "--two-level",
                               "--columnar",
                               "--columnar --two-level",
                               "--non-redundant",
                               "--non-redundant --two-level" }) {
      runAndCheckPerLevelTable(flags, network);
    }
  }
}

TEST_CASE("Reporting: the per-level table survives the multi-trial restore [fast][core][mapeq]")
{
  // The best trial is seldom the last one of five, and is then made again from its list of paths. The
  // tree engine and the columnar one score that tree in different ways.
  for (const char* network : { "examples/networks/ninetriangles.net", "examples/networks/states.net" }) {
    for (const char* flags : { "--num-trials 5",
                               "--two-level --num-trials 5",
                               "--columnar --num-trials 5",
                               "--columnar --two-level --num-trials 5",
                               "--non-redundant --num-trials 5",
                               "--non-redundant --two-level --num-trials 5" }) {
      runAndCheckPerLevelTable(flags, network);
    }
  }
}

namespace {

  // An Erdos-Renyi graph with no module structure, from a hand-rolled LCG so the
  // instance is identical on every platform (the columnar one-level fallback has to
  // actually fire for the test below to mean anything, and that depends on the
  // instance). n=80, p=0.2 gives 610 links and a search result worse than the
  // all-in-one-module partition.
  void addErdosRenyiLinks(InfomapWrapper& im, unsigned int n, double p)
  {
    unsigned long long x = 12345;
    for (unsigned int i = 1; i <= n; ++i) {
      for (unsigned int j = i + 1; j <= n; ++j) {
        x = (1103515245ULL * x + 12345ULL) % 2147483648ULL;
        if (static_cast<double>(x) / 2147483648.0 < p)
          im.addLink(i, j, 1.0);
      }
    }
  }

} // namespace

TEST_CASE("Columnar: the one-level fallback prices the partition it installs [fast][core][mapeq]")
{
  // The tree has one module when the search ends in something worse than that, so the codelength is that
  // of a partition with one module, and not that of a tree without modules.
  //
  // With --entropy-corrected the two are equal, as there are N - 1 free parameters in both: one
  // codebook with N nodes in it. The index codebook of the one module has a single codeword, which is no
  // free parameter, and the module has all the flow and so no exit codeword.
  InfomapWrapper im(defaultFlags("--columnar --entropy-corrected"));
  addErdosRenyiLinks(im, 80, 0.2);
  im.run();

  REQUIRE(im.numTopModules() == 1); // the fallback fired
  CHECK(im.codelength() == doctest::Approx(im.getOneLevelCodelength()).epsilon(1e-9));
  checkPerLevelTableSumsToCodelength(im, "columnar one-level fallback");

  // The base map equation charges nothing per node, so there the two coincide and
  // nothing about the fallback moves.
  InfomapWrapper plain(defaultFlags("--columnar"));
  addErdosRenyiLinks(plain, 80, 0.2);
  plain.run();
  REQUIRE(plain.numTopModules() == 1);
  CHECK(plain.codelength() == doctest::Approx(plain.getOneLevelCodelength()).epsilon(1e-12));
}

TEST_CASE("Reporting: a fixed flat partition is scored on the columnar path too [fast][core][mapeq]")
{
  // --no-infomap with a two-level partition does not go through initTree(), and has to write the
  // codelength of each module too.
  InfomapWrapper im(defaultFlags("--columnar --no-infomap --two-level"));
  addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");
  infomap::test::setInitialPartition(im, { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 } });
  im.run();

  checkPerLevelTableSumsToCodelength(im, "columnar --no-infomap flat partition");
  CHECK(im.root().codelength() > 0.0);
  for (const auto& module : im.root())
    CHECK(module.codelength() > 0.0);
}

} // namespace test
} // namespace infomap
