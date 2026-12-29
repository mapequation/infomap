#include "vendor/doctest.h"

#include "Infomap.h"
#include "output/Output.h"
#include "utils/infomath.h"

#include "TestUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using InfomapWrapper = infomap::test::InfomapWithTestEngine;
using infomap::InfoNode;

std::string columnarFlags(const std::string& extraFlags = "")
{
  return infomap::test::defaultFlags("--columnar " + extraFlags);
}

struct FixedPartitionResult {
  double codelength;
  double indexCodelength;
};

FixedPartitionResult evaluateFixedPartition(const std::string& extraFlags, bool columnar, bool selfLink = false, bool metadata = false)
{
  std::string flags = "--seed 123 --num-trials 1 --silent --no-infomap";
  if (!extraFlags.empty())
    flags += " " + extraFlags;
  if (columnar)
    flags += " --columnar";
  if (metadata)
    flags += " --meta-data " + infomap::test::fixturePath("meta/twotriangles.meta");

  InfomapWrapper im(flags);
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");
  if (selfLink)
    im.addLink(1, 1, 10.0);
  infomap::test::setInitialPartition(im, { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 } });
  im.run();

  CHECK(std::isfinite(im.codelength()));
  CHECK(std::isfinite(im.getIndexCodelength()));
  CHECK(im.codelength() >= 0.0);
  CHECK(im.getIndexCodelength() >= -1e-12);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
  return { im.codelength(), im.getIndexCodelength() };
}

FixedPartitionResult evaluateFixedStatePartition(bool columnar)
{
  std::string flags = "--seed 123 --num-trials 1 --silent --no-infomap";
  if (columnar)
    flags += " --columnar";

  InfomapWrapper im(flags);
  infomap::test::readNetworkFixture(im, "states.net");
  infomap::test::setInitialPartition(im, { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 } });
  im.run();

  CHECK(std::isfinite(im.codelength()));
  CHECK(std::isfinite(im.getIndexCodelength()));
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } }, true);
  return { im.codelength(), im.getIndexCodelength() };
}

// Fixed-partition codelength on the co-located state fixtures. `network` is
// states_shared_physical.net (two states of one physical node in one module) or
// states_distinct_physical.net (the same links, no shared physical node).
double evaluateColocatedStatePartition(const char* network, bool columnar, bool metadata)
{
  std::string flags = "--seed 123 --num-trials 1 --silent --no-infomap";
  if (columnar)
    flags += " --columnar";
  if (metadata)
    flags += " --meta-data " + infomap::test::fixturePath("meta/states_crossing.meta");

  InfomapWrapper im(flags);
  infomap::test::readNetworkFixture(im, network);
  infomap::test::setInitialPartition(im, { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 } });
  im.run();

  CHECK(std::isfinite(im.codelength()));
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } }, true);
  return im.codelength();
}

TEST_CASE("Columnar composes the metadata and physical-node codebooks [fast][core][partition][columnar][meta]")
{
  // The two codebooks are independent, so what each of them adds is the same with and without the other
  // one (#1012). That is tested as two differences, as it holds however the terms are scaled.
  const double sharedMeta = evaluateColocatedStatePartition("states_shared_physical.net", true, true);
  const double distinctMeta = evaluateColocatedStatePartition("states_distinct_physical.net", true, true);
  const double sharedPlain = evaluateColocatedStatePartition("states_shared_physical.net", true, false);
  const double distinctPlain = evaluateColocatedStatePartition("states_distinct_physical.net", true, false);

  // The physical-node codebook saves the same amount with and without metadata.
  infomap::test::checkApproxCodelength(sharedMeta - distinctMeta, sharedPlain - distinctPlain);
  infomap::test::checkApproxCodelength(sharedPlain - distinctPlain, -0.330578512396694);

  // The metadata term costs the same amount with and without the aggregation.
  infomap::test::checkApproxCodelength(sharedMeta - sharedPlain, distinctMeta - distinctPlain);
  infomap::test::checkApproxCodelength(distinctMeta - distinctPlain, 0.915516344471709);
}

TEST_CASE("Columnar reports its own composed codelength across trials [fast][core][partition][columnar][meta]")
{
  // With more than one trial the tree of the best one is made again, and the objective of the other
  // engine would score that one with the meta data alone (#1012).
  auto search = [](unsigned int numTrials) {
    InfomapWrapper im("--seed 123 --num-trials " + std::to_string(numTrials) + " --silent --two-level --columnar --meta-data " + infomap::test::fixturePath("meta/states_crossing.meta"));
    infomap::test::readNetworkFixture(im, "states_shared_physical.net");
    im.run();
    infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } }, true);
    return im.codelength();
  };

  const double oneTrial = search(1);
  infomap::test::checkApproxCodelength(oneTrial, 2.247219446970401);
  // Same partition, same objective: more trials must not change the number that
  // is reported and written out.
  infomap::test::checkApproxCodelength(search(2), oneTrial);
  infomap::test::checkApproxCodelength(search(10), oneTrial);
}

TEST_CASE("Meta-data on higher-order input diverges between the engines by design [fast][core][partition][columnar-differential][meta]")
{
  // The exception from the tests below, where the two engines agree.
  //
  // Metadata and physical nodes have codebooks of their own over the same leaf nodes. The columnar
  // engine has a correction for each, and the corrections are added. The tree engine has one class for
  // each objective, and picks the one for metadata (#1012).
  //
  // So a lower codelength with --columnar is no error: it is another objective for the same partition.
  // Both values are here so that a change in either engine shows.
  const double tree = evaluateColocatedStatePartition("states_shared_physical.net", false, true);
  const double columnar = evaluateColocatedStatePartition("states_shared_physical.net", true, true);

  infomap::test::checkApproxCodelength(tree, 2.577797959367095);
  infomap::test::checkApproxCodelength(columnar, 2.247219446970401);
  CHECK(columnar < tree);

  // The divergence needs BOTH conditions. Without metadata the two engines score
  // the same objective, and with metadata but no co-located states (states.net
  // splits its shared physical node across the modules) the physical-node
  // codebook saves nothing, so they agree there too -- which is why the existing
  // meta+state coverage never saw this.
  infomap::test::checkApproxCodelength(evaluateColocatedStatePartition("states_shared_physical.net", true, false),
                                       evaluateColocatedStatePartition("states_shared_physical.net", false, false));
  const auto treeSplit = evaluateFixedStatePartition(false);
  const auto columnarSplit = evaluateFixedStatePartition(true);
  infomap::test::checkApproxCodelength(columnarSplit.codelength, treeSplit.codelength);
}

TEST_CASE("Fixed partitions have the same codelength in both engines [fast][core][partition][columnar-differential]")
{
  // Not --meta-data on a network with state nodes, see the test above. `--meta-data-rate 2` is on a
  // first-order network here, where there is no second codebook.
  struct TestCase {
    const char* flags;
    bool selfLink;
    bool metadata;
  };
  const TestCase cases[] = {
    { "", false, false },
    { "--directed", false, false },
    { "--directed --recorded-teleportation", false, false },
    { "--markov-time 2", false, false },
    { "--variable-markov-time", false, false },
    { "--regularized", false, false },
    { "--entropy-corrected", false, false },
    { "--meta-data-rate 2", false, true },
    { "--directed --recorded-teleportation", true, false },
  };

  for (const auto& testCase : cases) {
    INFO("flags: " << testCase.flags);
    CAPTURE(testCase.selfLink);
    CAPTURE(testCase.metadata);
    const auto tree = evaluateFixedPartition(testCase.flags, false, testCase.selfLink, testCase.metadata);
    const auto columnar = evaluateFixedPartition(testCase.flags, true, testCase.selfLink, testCase.metadata);
    infomap::test::checkApproxCodelength(columnar.codelength, tree.codelength);
    infomap::test::checkApproxCodelength(columnar.indexCodelength, tree.indexCodelength);
  }

  const auto treeState = evaluateFixedStatePartition(false);
  const auto columnarState = evaluateFixedStatePartition(true);
  infomap::test::checkApproxCodelength(columnarState.codelength, treeState.codelength);
  infomap::test::checkApproxCodelength(columnarState.indexCodelength, treeState.indexCodelength);
}

TEST_CASE("Two-level search finds the same optimum in both engines [fast][core][partition][columnar-differential]")
{
  auto runTwoLevel = [](bool columnar) {
    std::string flags = "--seed 123 --num-trials 5 --silent --two-level";
    if (columnar)
      flags += " --columnar";
    InfomapWrapper im(flags);
    infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");
    im.run();
    CHECK(im.maxTreeDepth() == 2); // --two-level must not build a deeper hierarchy
    infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
    return im.codelength();
  };

  const double tree = runTwoLevel(false);
  const double columnar = runTwoLevel(true);
  infomap::test::checkApproxCodelength(columnar, tree);
}

TEST_CASE("Columnar search under recorded teleportation is not worse than the tree engine [fast][core][partition][columnar-differential]")
{
  // The stored enter and exit flow of a node has its teleport flow in it. A move loop that adds the
  // teleport flow of a module on top of that counts it twice (#1042). The codelength in the end is right
  // also then, but the search has looked for something else and ends above the tree engine.
  for (const char* network : { "clique_ring.net", "unbalanced_hierarchy.net" }) {
    CAPTURE(network);
    auto search = [network](bool columnar) {
      InfomapWrapper im(std::string("--silent --two-level --directed --recorded-teleportation --seed 1 --num-trials 1") + (columnar ? " --columnar" : ""));
      im.readInputData(infomap::test::networkFixturePath(network));
      im.run();
      return im.codelength();
    };
    CHECK(search(true) <= search(false) + 1e-9);
  }
}

TEST_CASE("Columnar module merge prices recorded teleportation [fast][core][partition][columnar-differential][meta]")
{
  // A merge of two modules has to be priced with their teleport flow too, as the score is, or merges that
  // the objective rewards are rejected (#1357). The metadata correction is there since modules are only
  // merged with a correction for an attribute.
  auto search = [](bool columnar) {
    InfomapWrapper im(std::string("--silent --directed --recorded-teleportation --seed 1 --num-trials 1 --meta-data ")
                      + infomap::test::fixturePath("meta/ninetriangles_crossing.meta") + (columnar ? " --columnar" : ""));
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    return im.codelength();
  };
  CHECK(search(true) <= search(false) + 1e-9);
}

TEST_CASE("Columnar dissolve turns the symmetric nine-triangles optimum ragged [fast][core][partition][columnar]")
{
  // The columnar search has all leaf nodes at the same depth. After it the modules that do not pay for
  // their index codebook are dissolved, which makes the tree ragged. These are nine triangles in three
  // modules: two of them stay, with their triangles at depth 3, and the third is dissolved, with its
  // triangles at depth 2. That is the partition of the tree engine too (#1074).
  InfomapWrapper im(columnarFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();
  infomap::test::checkRunSanity(im);

  CHECK(im.codelength() == doctest::Approx(3.371875026).epsilon(1e-8));
  CHECK(im.numTopModules() == 5);
  CHECK(im.maxTreeDepth() == 3);
  // Ragged: three top modules are leaf modules (the dissolved super-group's
  // triangles) and two are modules of modules (the super-groups still nested).
  unsigned int leafModuleTops = 0, nestedTops = 0;
  for (const auto& top : im.root()) {
    if (top.isLeafModule())
      ++leafModuleTops;
    else if (!top.isLeaf())
      ++nestedTops;
  }
  CHECK(leafModuleTops == 3);
  CHECK(nestedTops == 2);
  // No module has both leaf nodes and modules in it (#990). Only modules are lifted, so all children of a
  // module are leaf nodes or all are modules.
  for (const InfoNode& module : im.root().modules()) {
    if (module.isLeafModule())
      continue;
    for (const InfoNode& child : module)
      CHECK_FALSE(child.isLeaf());
  }
}

TEST_CASE("Columnar dissolve is never worse than the equal-depth stack it starts from [fast][core][partition][columnar]")
{
  // The pass proposes a ragged tree scored on the base map equation, but commits it
  // only if it lowers the codelength on the TRUE objective. Under --non-redundant the
  // proposal is not a gain, so the run must fall back to the equal-depth stack
  // unchanged.
  const auto codelength = [](const std::string& flags) {
    InfomapWrapper im(columnarFlags(flags));
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    infomap::test::checkRunSanity(im);
    return im.codelength();
  };
  // A clear improvement with the standard map equation
  CHECK(codelength("") < 3.38583082 - 1e-6);
  // Not worse with --non-redundant. The gain is calculated with the standard map equation, and is no gain
  // here, so the tree is to be kept as it is. The value is calculated in Python from the closed form.
  CHECK(codelength("--non-redundant") == doctest::Approx(3.077553137896).epsilon(1e-7));
}

TEST_CASE("Columnar dissolve leaves no module that pays to dissolve [fast][core][partition][columnar]")
{
  // The pass prices a module again only when it comes first in its queue, on the ground
  // that a dissolve can only lower the gain of its siblings. Check the result without
  // that argument: price every module of modules left in the tree against its parent.
  // Triangles in groups of 2 to 7, the groups in clusters of 2 to 6, linked in rings with
  // weights that vary, so that some groups and clusters pay for their codebook and others
  // do not.
  const auto addNetwork = [](InfomapWrapper& im) {
    std::mt19937 random(3);
    const auto weight = [&random](double scale) { return scale * (1 + random() % 8); };
    unsigned int numNodes = 0;
    const auto addRing = [&](const std::vector<unsigned int>& nodes, double scale) {
      for (std::size_t i = 0; i < nodes.size(); ++i)
        im.addLink(nodes[i], nodes[(i + 1) % nodes.size()], weight(scale));
    };
    std::vector<unsigned int> clusters;
    for (unsigned int c = 0; c < 24; ++c) {
      std::vector<unsigned int> groups;
      const unsigned int numGroups = 2 + random() % 5;
      for (unsigned int g = 0; g < numGroups; ++g) {
        std::vector<unsigned int> triangles;
        const unsigned int numTriangles = 2 + random() % 6;
        for (unsigned int i = 0; i < numTriangles; ++i) {
          addRing({ numNodes, numNodes + 1, numNodes + 2 }, 4.0);
          triangles.push_back(numNodes);
          numNodes += 3;
        }
        addRing(triangles, 1.0);
        groups.push_back(triangles.front() + 1);
      }
      addRing(groups, 0.5);
      clusters.push_back(groups.front() + 1);
    }
    addRing(clusters, 0.25);
  };

  unsigned int numDissolvedRuns = 0;
  for (const std::string extraFlags : { "", "--markov-time 0.5", "--markov-time 2", "-d --markov-time 0.5", "--entropy-corrected --markov-time 2" }) {
    CAPTURE(extraFlags);
    InfomapWrapper im(columnarFlags(extraFlags));
    addNetwork(im);
    im.run();
    infomap::test::checkRunSanity(im);

    std::set<unsigned int> leafModuleDepths;
    for (const InfoNode& module : im.root().modules()) {
      if (module.isLeafModule()) {
        unsigned int depth = 0;
        for (const InfoNode* node = &module; !node->isRoot(); node = node->parent())
          ++depth;
        leafModuleDepths.insert(depth);
      }
      if (module.isRoot() || module.isLeafModule())
        continue;
      const InfoNode& parent = *module.parent();
      const auto indexTerm = [](double exitFlow, const std::vector<double>& enterFlows) {
        double use = exitFlow;
        double sumPlogp = infomap::infomath::plogp(exitFlow);
        for (const double flow : enterFlows) {
          use += flow;
          sumPlogp += infomap::infomath::plogp(flow);
        }
        return infomap::infomath::plogp(use) - sumPlogp;
      };
      std::vector<double> own, before, after;
      for (const auto& child : module)
        own.push_back(child.data.enterFlow);
      after = own;
      for (const auto& child : parent) {
        before.push_back(child.data.enterFlow);
        if (&child != &module)
          after.push_back(child.data.enterFlow);
      }
      const double parentExit = parent.isRoot() ? 0.0 : parent.data.exitFlow;
      const double gain = indexTerm(parentExit, before) + indexTerm(module.data.exitFlow, own) - indexTerm(parentExit, after);
      CHECK(gain < 1e-9);
    }
    if (leafModuleDepths.size() > 1)
      ++numDissolvedRuns;
  }
  CHECK(numDissolvedRuns > 0);
}

TEST_CASE("Columnar dissolve reports the codelength a re-score of its own tree gives [fast][core][partition][columnar]")
{
  // The codelength after the dissolution is what the search had minus the gain that the dissolution has
  // calculated, without scoring the ragged tree again (#1074). That is right only if no other term
  // changes. So it must be what --no-infomap -c gives for the written tree, which scores all of it.
  // Modules are dissolved with all of these flags, but not with -d alone. With --non-redundant the tree
  // is scored again anyway.
  const std::string treePath = "columnar_dissolve_roundtrip.tree";
  // With five trials the best one is seldom the last. Then a stack and a tree are made from its paths
  // first, where a run with one trial has both already.
  for (const std::string flags : { columnarFlags(""), columnarFlags("--entropy-corrected"), columnarFlags("-d --entropy-corrected"), columnarFlags("--markov-time 0.8"), std::string("--columnar --seed 123 --num-trials 5 --silent") }) {
    CAPTURE(flags);
    InfomapWrapper im(flags);
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    infomap::test::checkRunSanity(im);
    // The stamps the pass wrote (no re-score) sum to the headline: root plus every module.
    double stamped = 0.0;
    for (const InfoNode& module : im.root().modules())
      stamped += module.codelength;
    CHECK(stamped == doctest::Approx(im.codelength()).epsilon(1e-9));
    // At least one triangle is a top module, which the search itself never gives as all leaf nodes are at
    // the same depth. How many of the modules above them that are left differs between platforms, as
    // there are ties, so that is not tested.
    unsigned int leafModuleTops = 0;
    for (const auto& top : im.root())
      if (top.isLeafModule())
        ++leafModuleTops;
    REQUIRE(leafModuleTops > 0);

    im.writeTree(treePath);
    InfomapWrapper scored(flags + " --no-infomap --cluster-data " + treePath);
    scored.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    scored.run();
    std::remove(treePath.c_str());
    CHECK(scored.codelength() == doctest::Approx(im.codelength()).epsilon(1e-9));
  }
}

TEST_CASE("The columnar -F search reports the codelength of the tree it writes [fast][core][partition][columnar]")
{
  // It searches once inside the modules of the hierarchy it has grown. What that finds can be longer
  // than what was there, and is then not to be taken.
  struct TestCase {
    const char* network;
    const char* flags;
  };
  const TestCase cases[] = {
    { "clique_ring.net", "--seed 3" },
    { "unbalanced_hierarchy.net", "--seed 1" },
    { "unbalanced_hierarchy.net", "--seed 2" },
  };
  const std::string treePath = "columnar_fast_roundtrip.tree";
  for (const auto& testCase : cases) {
    CAPTURE(testCase.network);
    CAPTURE(testCase.flags);
    const std::string flags = std::string("--columnar -F -d --num-trials 1 --silent ") + testCase.flags;
    InfomapWrapper im(flags);
    im.readInputData(infomap::test::networkFixturePath(testCase.network));
    im.run();
    infomap::test::checkRunSanity(im);

    im.writeTree(treePath);
    InfomapWrapper scored(flags + " --no-infomap --cluster-data " + treePath);
    scored.readInputData(infomap::test::networkFixturePath(testCase.network));
    scored.run();
    std::remove(treePath.c_str());
    CHECK(scored.codelength() == doctest::Approx(im.codelength()).epsilon(1e-9));
  }
}

TEST_CASE("Columnar dissolve keeps the top modules and their charge under --preferred-number-of-modules (#1068) [fast][core][partition][columnar]")
{
  // The |K - K_pref| penalty prices the number of top modules, so the dissolve spares
  // them and dissolves below. Two disjoint, identical copies of ninetriangles: one top
  // module would cost exactly the bit the bias saves (one bit to name the copy), so the
  // top stays at two modules and K_pref = 1 charges the root 1 bit. The pass stamps
  // the kept nodes from its own terms: without that bit in the root's stamp the per-node
  // codelengths sum to 1 bit under the reported codelength.
  InfomapWrapper im(columnarFlags("--preferred-number-of-modules 1"));
  {
    std::ifstream in(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    std::string line;
    while (std::getline(in, line)) {
      std::istringstream fields(line);
      unsigned int source = 0, target = 0;
      double weight = 1.0;
      if (line.empty() || line[0] == '#' || line[0] == '*' || !(fields >> source >> target))
        continue;
      fields >> weight;
      im.addLink(source, target, weight);
      im.addLink(source + 100, target + 100, weight);
    }
  }
  im.run();
  infomap::test::checkRunSanity(im);

  REQUIRE(im.numTopModules() == 2);
  // The pass fired: leaves at more than one depth.
  std::set<unsigned int> leafDepths;
  for (auto it = im.iterTree(); !it.isEnd(); ++it)
    if (it->isLeaf())
      leafDepths.insert(it.depth());
  REQUIRE(leafDepths.size() > 1);
  double stamped = 0.0;
  for (const InfoNode& module : im.root().modules())
    stamped += module.codelength;
  CHECK(stamped == doctest::Approx(im.codelength()).epsilon(1e-9));
}

TEST_CASE("Columnar --preferred-number-of-modules merges modules across connected components (#1407) [fast][core][partition][columnar]")
{
  // No link joins two of the six triangles, so a move loop that only looks at the modules of neighbours
  // never gets below six modules. A unit without links is therefore offered the modules of the next
  // units in the sweep, so that the preferred number of modules can merge components. The tree engine
  // does that with random moves, and gives the same codelengths.
  //
  // checkRunSanity() is not used, as the index codelength is rounded to just below zero when there is no
  // flow between the top modules (#1416). Nor is a structured binding, as this is C++14.
  for (const auto& run : { std::pair<std::string, double> { "--two-level", 3.169925001442311 }, { "", 1.5849625007211543 } }) {
    const std::string& search = run.first;
    const double expected = run.second;
    CAPTURE(search);
    InfomapWrapper im(columnarFlags(search + " --preferred-number-of-modules 2"));
    for (unsigned int t = 0; t < 6; ++t) {
      const unsigned int a = 3 * t;
      im.addLink(a, a + 1);
      im.addLink(a + 1, a + 2);
      im.addLink(a + 2, a);
    }
    im.run();
    CHECK(im.numTopModules() == 2);
    CHECK(im.codelength() == doctest::Approx(expected).epsilon(1e-9));
  }
}

namespace {
// Equal planted groups of groupSize nodes: each link starts at a random node and ends, three
// times in ten, at any random node, otherwise at a random node of the same group. The
// generator is written out so that every standard library gives the same network.
std::set<std::pair<unsigned int, unsigned int>> plantedGroupLinks(unsigned int numNodes, unsigned int groupSize, unsigned int meanDegree)
{
  std::uint64_t state = 1;
  const auto next = [&state](unsigned int below) {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<unsigned int>((state >> 33) % below);
  };
  std::set<std::pair<unsigned int, unsigned int>> links;
  for (unsigned int i = 0; i < numNodes * meanDegree / 2; ++i) {
    const unsigned int a = next(numNodes);
    const bool anywhere = next(100) < 30;
    const unsigned int b = anywhere ? next(numNodes) : (a / groupSize) * groupSize + next(groupSize);
    if (a != b)
      links.emplace(std::min(a, b), std::max(a, b));
  }
  return links;
}
} // namespace

TEST_CASE("Columnar removes a lowest module level that does not pay for itself (#1539) [fast][core][partition][columnar]")
{
  // The search finds the planted groups as the top modules, with small modules in them. No merge of two of
  // those makes the codelength shorter, but it gets shorter without them all. The bound is just above the
  // codelength of the planted partition. `without` is what the search gives if it does not try that.
  //
  // There are 9,000 nodes in six groups since every seed then ends in the same place, with libc++ as with
  // libstdc++, which shuffle differently. With small groups some seeds find the planted partition anyway.
  struct Run {
    std::string flags;
    double without;
  };
  const auto links = plantedGroupLinks(9000, 1500, 15);
  for (const Run& run : {
           Run{ "", 12.3379 }, // one trial: the hierarchical result itself
           Run{ "-F", 12.3379 },
           Run{ "--num-trials 2", 12.9712 }, // the flat-first trial's second start
           Run{ "--num-trials 2 -F", 12.9712 },
       }) {
    CAPTURE(run.flags);
    CAPTURE(run.without);
    InfomapWrapper im(columnarFlags("--seed 1 " + run.flags));
    for (const auto& link : links)
      im.addLink(link.first, link.second);
    im.run();
    infomap::test::checkRunSanity(im);
    CHECK(im.codelength() < 12.0492);
    CHECK(im.maxTreeDepth() == 2);
  }
}

TEST_CASE("Columnar level split seeds its piece move loop with ids it has slots for (#1375) [fast][core][partition][columnar]")
{
  // A split of modules puts the pieces together again in a move loop that has room for as many modules as
  // there are pieces, and starts with the ids of the modules that the pieces are in. An empty module that
  // kept its id would make an id too large for that. These links of aucs.net empty a module. The
  // sanitizer job finds the write past the end if the stack does not remove it.
  const std::string network = "columnar_split_seed_1375.net";
  {
    std::ofstream out(network);
    out << "*Intra\n"
        << "1 29 27 1\n5 29 32 1\n4 30 1 1\n2 30 32 1\n4 30 32 1\n2 30 58 1\n"
        << "2 32 4 1\n2 32 5 1\n4 32 5 1\n5 32 5 1\n2 32 7 1\n";
  }
  InfomapWrapper im(infomap::test::defaultFlags("--columnar --num-trials 10 --seed 1"));
  im.readInputData(network);
  im.run();
  std::remove(network.c_str());
  infomap::test::checkRunSanity(im);
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
TEST_CASE("Columnar regularized multilayer codes the per-layer teleport prior as the tree engine does (#828) [fast][core][partition][regularized]")
{
  // Regularized multilayer flow teleports within the layer of the walker, so the teleport flow of a module
  // is a sum over layers, with the totals of each. The two engines have to agree on it.
  const std::string network = infomap::test::repoPath("examples/networks/multilayer_intra.net");
  const std::string treePath = "columnar_regularized_multilayer_result_states.tree";
  const std::string fixedPath = "columnar_regularized_multilayer_fixed_states.tree";
  {
    // Both layers split, so every module has teleport flow to and from the rest of its layers.
    std::ofstream fixed(fixedPath);
    fixed << "# path flow name state_id node_id layer_id\n"
          << "1:1 0 \"i\" 0 1 1\n1:2 0 \"l\" 1 4 1\n1:3 0 \"m\" 2 5 1\n1:4 0 \"j\" 5 2 2\n"
          << "2:1 0 \"i\" 3 1 2\n2:2 0 \"j\" 4 2 1\n2:3 0 \"k\" 6 3 1\n2:4 0 \"k\" 7 3 2\n"
          << "2:5 0 \"l\" 8 4 2\n2:6 0 \"m\" 9 5 2\n";
  }
  const auto score = [&network](const std::string& flags, const std::string& tree) {
    InfomapWrapper im(infomap::test::defaultFlags(flags + " --no-infomap --cluster-data " + tree));
    im.readInputData(network);
    im.run();
    return im.codelength();
  };
  for (const std::string flags : { "--regularized", "--regularized --directed" }) {
    CAPTURE(flags);
    infomap::test::checkApproxCodelength(score("--columnar " + flags, fixedPath), score(flags, fixedPath), 1e-9);

    double treeSearch = 0.0;
    {
      InfomapWrapper tree(infomap::test::defaultFlags(flags));
      tree.readInputData(network);
      tree.run();
      treeSearch = tree.codelength();
    }
    double columnarSearch = 0.0;
    {
      InfomapWrapper columnar(infomap::test::defaultFlags("--columnar " + flags));
      columnar.readInputData(network);
      columnar.run();
      columnarSearch = columnar.codelength();
      infomap::writeTree(columnar.result(), treePath, true);
    }
    infomap::test::checkApproxCodelength(score(flags, treePath), columnarSearch, 1e-9);
    CHECK(columnarSearch <= treeSearch + 1e-9);
  }
  std::remove(treePath.c_str());
  std::remove(fixedPath.c_str());
}
#endif

TEST_CASE("Soft cluster-data seeds the columnar search [fast][core][partition][columnar][cluster-data]")
{
  // The search has to start from the partition in --cluster-data (#824).
  //
  // The network is 32 triangles in a ring, and the partition has one module for each. That is too many
  // for the map equation, so it is worse than what the search finds from scratch. But the search ends in
  // something better than both when it starts there. That takes a merge of modules, which is not even
  // tried without a correction for an attribute when the partition is the result of a search, but must
  // be when it is given.
  auto twoLevel = [](const std::string& extraFlags) {
    InfomapWrapper im("--seed 123 --num-trials 1 --silent --two-level --columnar" + extraFlags);
    infomap::test::readNetworkFixture(im, "clique_ring.net");
    im.run();
    return im.codelength();
  };
  const std::string seed = " --cluster-data " + infomap::test::clusterFixturePath("clique_ring_planted.clu");

  const double inputPartition = twoLevel(seed + " --no-infomap");
  const double fromScratch = twoLevel("");
  const double fromSeed = twoLevel(seed);

  infomap::test::checkApproxCodelength(inputPartition, 3.6524101186092026);
  infomap::test::checkApproxCodelength(fromSeed, 3.5661656266226012);
  // The seed is not discarded (that is the bug), and continuing from it beats both the
  // partition supplied and the from-scratch search.
  CHECK(fromSeed < fromScratch - 1e-9);
  CHECK(fromSeed < inputPartition - 1e-9);
  // There is no fixed value for `fromScratch`. All triangles are alike, so which two are merged first is
  // decided by rounding, and that differs between compilers. The search from the partition has no such
  // ties.
}

TEST_CASE("Columnar never returns worse than the soft cluster-data partition [fast][core][partition][columnar][cluster-data]")
{
  // A search from --cluster-data must not end in something worse than that (#824). The search itself cannot
  // get worse than the stack it starts from, but a ragged tree is changed to fit a stack. So the result
  // is compared with the codelength of the tree too, and the tree is given back exactly as it was if
  // nothing is better.
  auto run = [](const std::string& clusterFile, const std::string& extraFlags) {
    InfomapWrapper im("--seed 123 --num-trials 1 --silent --columnar --cluster-data " + infomap::test::clusterFixturePath(clusterFile) + extraFlags);
    infomap::test::readNetworkFixture(im, "clique_ring.net");
    im.run();
    return im.codelength();
  };
  const double inputPartition = run("clique_ring_planted.clu", " --no-infomap");
  CHECK(run("clique_ring_planted.clu", "") <= inputPartition + 1e-9);
  CHECK(run("clique_ring_planted.clu", " --two-level") <= inputPartition + 1e-9);
}

TEST_CASE("Columnar: hard cluster-data loaded during run preserves the imposed partition [fast][core][partition]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--columnar --cluster-data " + infomap::test::clusterFixturePath("twotriangles_two_modules.clu")));
  im.getConfig().clusterDataIsHard = true;
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

// --preferred-number-of-modules adds a term |K - K_pref| to the objective of the columnar search
// (PreferredModulesCorrection), as BiasedMapEquation does in the tree engine (#827). Here the
// two-level search gets to the number that is asked for, and a run without the flag is not affected.
TEST_CASE("Columnar --preferred-number-of-modules steers the two-level module count [fast][core][partition][columnar]")
{
  // Four 5-cliques in a ring joined by single bridge edges: the unbiased
  // two-level optimum is the four natural cliques.
  auto build = [](InfomapWrapper& im) {
    constexpr int C = 4, S = 5;
    auto nid = [](int c, int i) { return c * S + i + 1; };
    for (int c = 0; c < C; ++c)
      for (int i = 0; i < S; ++i)
        for (int j = i + 1; j < S; ++j)
          im.addLink(nid(c, i), nid(c, j));
    for (int c = 0; c < C; ++c)
      im.addLink(nid(c, 0), nid((c + 1) % C, 0));
  };
  auto topModules = [&](const std::string& extra) {
    InfomapWrapper im("--seed 123 --num-trials 1 --silent --two-level --columnar " + extra);
    build(im);
    im.run();
    return im.numTopModules();
  };

  CHECK(topModules("") == 4); // unbiased: the four natural cliques
  CHECK(topModules("--preferred-number-of-modules 1") == 1); // merge past structure
  CHECK(topModules("--preferred-number-of-modules 2") == 2);
  CHECK(topModules("--preferred-number-of-modules 3") == 3);
  CHECK(topModules("--preferred-number-of-modules 6") == 6); // split the cliques
}

// A feature node is not coded, so a module of modules with features only has no flow. The walker
// still enters its modules, and both engines have to charge for that.
TEST_CASE("Columnar charges a module of modules that holds only feature nodes [fast][core][partition][columnar-differential][bipartite]")
{
  const std::string treePath = "columnar_feature_modules.tree";
  std::ofstream(treePath) << "1:1:1 0 \"1\" 1\n1:1:2 0 \"2\" 2\n1:2:1 0 \"3\" 3\n1:2:2 0 \"4\" 4\n"
                          << "2:1:1 0 \"5\" 5\n2:1:2 0 \"6\" 6\n2:2:1 0 \"7\" 7\n2:2:2 0 \"8\" 8\n";
  auto codelength = [&](const std::string& engine) {
    InfomapWrapper im("--silent --no-infomap --cluster-data " + treePath + engine);
    im.setBipartiteStartId(5);
    for (const unsigned int node : { 1, 2 })
      for (const unsigned int feature : { 5, 6 })
        im.addLink(node, feature);
    for (const unsigned int node : { 3, 4 })
      for (const unsigned int feature : { 7, 8 })
        im.addLink(node, feature);
    im.addLink(1, 7, 0.5);
    im.run();
    REQUIRE(im.numLevels() == 3);
    return im.codelength();
  };
  const double ordinary = codelength("");
  const double columnar = codelength(" --columnar");
  std::remove(treePath.c_str());
  CHECK(columnar == doctest::Approx(ordinary).epsilon(1e-9));
}

TEST_CASE("Columnar refines the hierarchy also with a tune iteration limit above the largest int [fast][core][partition][columnar]")
{
  // The limit became negative, so the levels were not refined at all. A run with a limit uses the classic
  // search.
  const auto codelength = [](const std::string& flags) {
    InfomapWrapper im("--seed 123 --num-trials 1 --silent --directed --columnar-classic " + flags);
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    return im.codelength();
  };

  const double unlimited = codelength("");
  CHECK(codelength("--tune-iteration-limit 2147483648") == unlimited);
  CHECK(codelength("--tune-iteration-limit 4294967295") == unlimited);
}

TEST_CASE("Columnar does not charge the entropy correction in a network without links [fast][core][partition][columnar-differential]")
{
  for (const std::string flags : { "", " --two-level", " --no-infomap" }) {
    CAPTURE(flags);
    InfomapWrapper im("--silent --entropy-corrected --columnar" + flags);
    for (unsigned int node = 1; node <= 4; ++node)
      im.addNode(node);
    im.run();
    CHECK(im.codelength() == 0.0);
  }
}

} // namespace
