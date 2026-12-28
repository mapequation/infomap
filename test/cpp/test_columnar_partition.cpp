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

using infomap::InfomapWrapper;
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
  // The two codebooks are independent, so each one's contribution must be the
  // same whether or not the other is present. Asserted as two differences rather
  // than as pinned totals: a difference stays valid if the metadata term is ever
  // rescaled, and it states the property the fix is about instead of a number
  // that happens to fall out of it.
  //
  // Before #1012 addColumnarCorrections attached MemCorrection in an `else`
  // branch of the metadata one, so --meta-data on higher-order input dropped the
  // physical-node codebook: the first difference below was 0 instead of
  // -0.330578512396694.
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
  // restoreBestResult re-materializes the winning trial's tree through the OO
  // objective, which under --meta-data is metadata-only and therefore disagrees
  // with the composed value the columnar core actually optimized. The block is
  // guarded by m_trialsRun > 1, so the disagreement is invisible at one trial:
  // before #1012 broadened that guard from nonRedundant to columnarSearch, a
  // 2-trial run printed 2.247219447 to the console and wrote 2.577797959367095 to
  // the .tree/.json files. codelength() reads the same value the files do.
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

TEST_CASE("Meta-data on higher-order input diverges between OO and columnar by design [fast][core][partition][columnar-differential][meta]")
{
  // The documented exception to the rule the rest of this family enforces.
  //
  // Metadata and the physical-node codebook are independent codebooks over the
  // same leaves, and the columnar core scores both because corrections are
  // summed. The OO engine cannot: MetaMapEquation and MemMapEquation are sibling
  // `final` classes with different DeltaFlowDataTypes, so
  // InfomapOptimizer<Objective> holds exactly one, and initOptimizer picks
  // metadata. Composing them there means a new objective class, which is a
  // separate feature (#1012).
  //
  // So this is a deliberate divergence, not a tolerance to be loosened: -C
  // returns a lower codelength here because it is scoring a strictly richer
  // objective on the same partition. Both values are pinned so that a change to
  // either engine has to come here and say which one moved.
  const double oo = evaluateColocatedStatePartition("states_shared_physical.net", false, true);
  const double columnar = evaluateColocatedStatePartition("states_shared_physical.net", true, true);

  infomap::test::checkApproxCodelength(oo, 2.577797959367095);
  infomap::test::checkApproxCodelength(columnar, 2.247219446970401);
  CHECK(columnar < oo);

  // The divergence needs BOTH conditions. Without metadata the two engines score
  // the same objective, and with metadata but no co-located states (states.net
  // splits its shared physical node across the modules) the physical-node
  // codebook saves nothing, so they agree there too -- which is why the existing
  // meta+state coverage never saw this.
  infomap::test::checkApproxCodelength(evaluateColocatedStatePartition("states_shared_physical.net", true, false),
                                       evaluateColocatedStatePartition("states_shared_physical.net", false, false));
  const auto ooSplit = evaluateFixedStatePartition(false);
  const auto columnarSplit = evaluateFixedStatePartition(true);
  infomap::test::checkApproxCodelength(columnarSplit.codelength, ooSplit.codelength);
}

TEST_CASE("Fixed partitions have identical OO and columnar codelengths [fast][core][partition][columnar-differential]")
{
  // Exception: --meta-data on higher-order input. See the divergence test above
  // -- the columnar core composes the metadata and physical-node codebooks and
  // the OO objective dispatch selects one of them. The `--meta-data-rate 2` case
  // below is on a first-order network, where there is no second codebook, so it
  // still belongs to this family.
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
    const auto oo = evaluateFixedPartition(testCase.flags, false, testCase.selfLink, testCase.metadata);
    const auto columnar = evaluateFixedPartition(testCase.flags, true, testCase.selfLink, testCase.metadata);
    infomap::test::checkApproxCodelength(columnar.codelength, oo.codelength);
    infomap::test::checkApproxCodelength(columnar.indexCodelength, oo.indexCodelength);
  }

  const auto ooState = evaluateFixedStatePartition(false);
  const auto columnarState = evaluateFixedStatePartition(true);
  infomap::test::checkApproxCodelength(columnarState.codelength, ooState.codelength);
  infomap::test::checkApproxCodelength(columnarState.indexCodelength, ooState.indexCodelength);
}

TEST_CASE("Two-level search finds the same optimum on OO and columnar engines [fast][core][partition][columnar-differential]")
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

  const double oo = runTwoLevel(false);
  const double columnar = runTwoLevel(true);
  infomap::test::checkApproxCodelength(columnar, oo);
}

TEST_CASE("Columnar search under recorded teleportation is not worse than OO [fast][core][partition][columnar-differential]")
{
  // The network stores each node's enter/exit with its own teleport rates folded
  // in; the columnar move loop adds the teleport term per module itself, so
  // reading the stored rates as link flow counted teleportation twice and the
  // search optimized a biased objective (#1042). Reported codelengths stayed
  // right, the search did not: before the fix both rows ended above OO (6.4268
  // against 6.4183, 3.7808 against 3.7704 bits), with it below (6.4005, 3.7530).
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
  // The merge pass behind module coarsening priced each merge from link flow
  // only, without the module teleport enter/exit terms the exact score charges,
  // so it rejected merges the objective rewards (#1357). Here the metadata
  // correction turns the merge pass on: before the fix columnar ended at
  // 5.317367595 bits against OO's 5.265907296; with it, at OO's partition.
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
  // The columnar search builds an equal-depth stack; the terminal dissolve pass then
  // removes an intermediate module whose index codebook no longer pays for itself,
  // making the tree ragged. Nine triangles in three super-groups: two super-groups
  // stay nested (their triangles at depth 3) and the third dissolves (its triangles
  // top-level at depth 2), the same ragged optimum the OO dissolve reaches (#1074).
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
  // No module ever mixes a leaf node with a sub-module (#990) — the dissolve moves
  // only modules, so every internal node's children are all leaves or all modules.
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
  // Base: dissolve helps (a strict improvement over the equal-depth 3.38583082).
  CHECK(codelength("") < 3.38583082 - 1e-6);
  // --non-redundant: never worse — the base-estimated proposal is not a gain there, so
  // the guard reverts to the equal-depth stack's own codelength rather than committing a
  // worse tree. The golden is that stack's value, computed independently in Python from
  // the closed form (output/primer/rungs_models.py).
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
  // Under every objective but L* the pass decides and reports from its own
  // accounting -- base module-of-modules terms plus the entropy bias's free-parameter
  // count -- without re-scoring the ragged tree (#1074). That is exact only if no other
  // term moves, so check it end to end: the reported codelength must equal what
  // --no-infomap -c gives for the written tree, which scores it on the full stack.
  // Each configuration is one where the pass fires on ninetriangles (-d alone does not).
  const std::string treePath = "columnar_dissolve_roundtrip.tree";
  // The last entry runs five trials: the winner is then usually not the last trial, so
  // the pass seeds a stack from the best tree and materializes it before splicing,
  // rather than working on the last trial's own stack as the single-trial runs do.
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
    // The pass fired: at least one triangle was lifted to a top-level leaf module,
    // which the equal-depth three-level search never produces. Whether any super-module
    // survives beside it is platform-dependent (-d --entropy-corrected dissolves all
    // three on Linux and Windows and keeps two on macOS -- a libm tie), so only the
    // lifting is required here.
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
  // Six disjoint triangles: no link joins two of them, so a move loop that offers only
  // the modules of a unit's neighbours keeps every module inside one triangle, and the
  // search stopped at six top modules, a bit above K_pref for each. A unit without
  // links is now offered the modules of the next units in the sweep, so the bias can
  // merge components, as OO's random moves let it. Both engines then give the same
  // codelengths. Not checkRunSanity: with no flow between the top modules the index
  // codelength rounds to -1.5e-15 on both engines (#1416).
  // Not a structured binding: CAPTURE takes it into a lambda, which clang rejects under
  // OpenMP (the TSan job), and master builds as C++14 (#1404).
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
  // The hierarchical build finds the planted groups as its top level, over small modules
  // that no merge of two shortens. The search compares that three-level tree with the same
  // tree without its lowest module level, and moves single nodes from there. The bound is
  // just above the planted partition's codelength (12.0491). `without` is what the search
  // returns when it does not make the comparison.
  //
  // 9,000 nodes in six groups of 1,500: every seed from 1 to 12 ends at 12.0488 with
  // libc++ and with libstdc++, whose shuffles differ. Smaller networks do not pin this:
  // groups of 200 to 1,000 nodes reach the planted partition on 4 to 11 seeds of 12.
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
  // splitLevelModules recombines a level's pieces in a move loop with one module slot per
  // piece, seeded at each piece's level-(k+1) module. A module emptied by an earlier split
  // used to keep its id there, so a seed id could reach the piece count, and moveUnit wrote
  // past every per-module array: aucs.net under -C -N10 corrupted the heap. The stack now
  // drops an emptied module. These 11 of its links empty one; the sanitizer job reports
  // the overrun if the drop goes.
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
TEST_CASE("Columnar regularized multilayer codes the per-layer teleport prior as OO does (#828) [fast][core][partition][regularized]")
{
  // Regularized multilayer flow teleports within the walker's layer, so a module's teleport
  // enter/exit is a sum over layers against each layer's totals. The columnar core left it
  // out and scored the fixed partition below at 3.166264539 bits against OO's 3.654809409 (on
  // airline_europe.net its search reported 4.80 bits for a partition OO scores at 11.37).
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

    double ooSearch = 0.0;
    {
      InfomapWrapper oo(infomap::test::defaultFlags(flags));
      oo.readInputData(network);
      oo.run();
      ooSearch = oo.codelength();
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
    CHECK(columnarSearch <= ooSearch + 1e-9);
  }
  std::remove(treePath.c_str());
  std::remove(fixedPath.c_str());
}
#endif

TEST_CASE("Soft cluster-data seeds the columnar search [fast][core][partition][columnar][cluster-data]")
{
  // #824: the search built its optimizer from the leaf network and never
  // looked at the InfoNode tree, so a soft --cluster-data partition was read, echoed
  // in the options banner and then discarded. `-C -c` came out bit-identical to `-C`.
  //
  // The clique ring is the smallest input where that is visible: 32 triangles in a
  // ring, seeded with the planted one-module-per-triangle partition. The planted
  // partition is OVER-FINE for the map equation (adjacent triangles want merging), so
  // it is worse on its own than what the search finds from scratch -- yet continuing
  // from it lands in a better basin than either. It therefore pins both halves of the
  // fix: that the seed is consumed at all, and that the merge operator runs on an
  // externally supplied partition (it is skipped for the base objective on a partition
  // the engine's own aggregation produced, which has already settled every merge --
  // with it skipped this returned the planted partition unchanged, at 3.652410119).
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
  // fromScratch is deliberately NOT pinned. A ring of identical triangles is maximally
  // tied, so which pair of triangles the from-scratch aggregation merges first is decided
  // by floating-point ordering rather than by the objective, and that is a property of
  // the toolchain: 3.5695918914487512 on macOS clang and on every non-OpenMP build,
  // 3.5675... on gcc and MSVC with -fopenmp (the columnar core contains no OpenMP at all
  // -- enabling it only changes codegen). The seeded arm has no such freedom, since it
  // starts from the planted partition, and 3.5661656266226012 held on all five CI
  // toolchains.
}

TEST_CASE("Columnar never returns worse than the soft cluster-data partition [fast][core][partition][columnar][cluster-data]")
{
  // The other half of #824's impact: `-C -c` must not hand back something worse than
  // what the user supplied. The seeded search is gated on the true stack codelength, so
  // it cannot come out above the SEEDED STACK -- but a ragged input tree has to be
  // squared up to fit the strict-level stack, and the squared partition is not the
  // input. So the run also compares against the input tree's own codelength and keeps
  // the input when nothing beat it, which is the only way a ragged tree can be returned
  // exactly as given.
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

// #827: --preferred-number-of-modules is wired into the columnar engine as the
// |K - K_pref| move-loop bias (PreferredModulesCorrection), the columnar
// analogue of BiasedMapEquation. On the OO path this flag was dead under
// --columnar. Here we verify the columnar two-level search is steered to the
// requested module count, and that the flag-off run is unaffected.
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

} // namespace
