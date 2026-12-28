#include "vendor/doctest.h"

#include "Infomap.h"
#include "columnar/ColumnarTuning.h"
#include "network/ClusterMap.h"
#include "search/PartitionInput.h"
#include "utils/InfomapError.h"
#include "output/Output.h"
#include "output/PerLevelCodelength.h"
#include "search/ModuleSnapshot.h"

#include "TestUtils.h"

#include <array>
#include <random>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <iostream>
#include <fstream>
#include <functional>
#include <regex>
#include <sstream>
#include <tuple>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace {

// Give the leaf nodes of `im` the partition in a cluster file, as a run does
void initPartitionFromFile(infomap::InfomapBase& im, const std::string& filename, bool hard)
{
  const auto& network = im.network();
  const auto* layerNodeToStateId = network.isMultilayerNetwork() && im.getConfig().isMultilayerNetwork() ? &network.layerNodeToStateId() : nullptr;
  infomap::ClusterMap clusterMap;
  clusterMap.readClusterData(filename, layerNodeToStateId);
  const auto modules = infomap::resolvePartition(im.m_search, clusterMap.partition(), layerNodeToStateId).modules;
  im.m_search.initPartition(clusterMap, modules, hard);
}

using infomap::InfomapWrapper;
using infomap::InfoNode;
using infomap::NodePtr;

using EdgeKey = std::pair<unsigned int, unsigned int>;

std::vector<unsigned int> childStateIds(const InfoNode& node)
{
  std::vector<unsigned int> ids;
  for (const auto& child : node) {
    ids.push_back(child.stateId);
  }
  return ids;
}

std::map<EdgeKey, double> aggregatedInterModuleFlow(std::vector<InfoNode*>& nodes, bool undirected)
{
  std::map<EdgeKey, double> flows;
  for (auto* node : nodes) {
    for (const auto& edge : node->outEdges()) {
      auto module1 = node->index;
      auto module2 = edge.neighbour->index;
      if (module1 == module2) {
        continue;
      }
      if (undirected && module1 > module2) {
        std::swap(module1, module2);
      }
      flows[{ module1, module2 }] += edge.flow;
    }
  }
  return flows;
}

std::map<EdgeKey, double> aggregatedModuleFlow(InfoNode& root, bool undirected)
{
  std::map<EdgeKey, double> flows;
  for (auto& module : root) {
    for (const auto& edge : module.outEdges()) {
      auto module1 = module.index;
      auto module2 = edge.neighbour->index;
      if (module1 == module2) {
        continue;
      }
      if (undirected && module1 > module2) {
        std::swap(module1, module2);
      }
      flows[{ module1, module2 }] += edge.flow;
    }
  }
  return flows;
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

  InfomapWrapper im(flags);
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");
  if (selfLink)
    im.addLink(1, 1, 10.0);
  if (metadata)
    im.initMetaData(infomap::test::fixturePath("meta/twotriangles.meta"));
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

//! Sum InfoNode::codelength over every module including the root, i.e. the quantity
//! calcCodelengthOnTree(root(), true) returns. Leaves carry no codelength of their own.
double sumModuleCodelengths(const InfoNode& node)
{
  if (node.isLeaf()) {
    return 0.0;
  }
  double sum = node.codelength;
  for (const auto& child : node) {
    sum += sumModuleCodelengths(child);
  }
  return sum;
}

unsigned int numScoredModules(const InfoNode& node)
{
  if (node.isLeaf()) {
    return 0;
  }
  unsigned int count = node.codelength > 0.0 ? 1 : 0;
  for (const auto& child : node) {
    count += numScoredModules(child);
  }
  return count;
}

TEST_CASE("Columnar dissolve turns the symmetric nine-triangles optimum ragged [fast][core][partition][columnar][columnar-contract]")
{
  // The columnar search builds an equal-depth stack; the terminal dissolve pass then
  // removes an intermediate module whose index codebook no longer pays for itself,
  // making the tree ragged. Nine triangles in three super-groups: two super-groups
  // stay nested (their triangles at depth 3) and the third dissolves (its triangles
  // top-level at depth 2), the same ragged optimum the OO dissolve reaches (#1074).
  // Runs only when the active engine is columnar (the pass is columnar-only).
  if (infomap::test::testEngineFlags().find("--columnar") == std::string::npos)
    return;
  InfomapWrapper im(infomap::test::defaultFlags());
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

TEST_CASE("Columnar dissolve is never worse than the equal-depth stack it starts from [fast][core][partition][columnar][columnar-contract]")
{
  // The pass proposes a ragged tree scored on the base map equation, but commits it
  // only if it lowers the codelength on the TRUE objective. Under --non-redundant the
  // proposal is not a gain, so the run must fall back to the equal-depth stack
  // unchanged.
  if (infomap::test::testEngineFlags().find("--columnar") == std::string::npos)
    return;
  const auto codelength = [](const std::string& flags) {
    InfomapWrapper im(infomap::test::defaultFlags(flags));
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

TEST_CASE("Columnar dissolve leaves no module that pays to dissolve [fast][core][partition][columnar][columnar-contract]")
{
  // The pass prices a module again only when it comes first in its queue, on the ground
  // that a dissolve can only lower the gain of its siblings. Check the result without
  // that argument: price every module of modules left in the tree against its parent.
  if (infomap::test::testEngineFlags().find("--columnar") == std::string::npos)
    return;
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
    InfomapWrapper im(infomap::test::defaultFlags(extraFlags));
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

TEST_CASE("Columnar dissolve reports the codelength a re-score of its own tree gives [fast][core][partition][columnar][columnar-contract]")
{
  // Under every objective but L* the pass decides and reports from its own
  // accounting -- base module-of-modules terms plus the entropy bias's free-parameter
  // count -- without re-scoring the ragged tree (#1074). That is exact only if no other
  // term moves, so check it end to end: the reported codelength must equal what
  // --no-infomap -c gives for the written tree, which scores it on the full stack.
  // Each configuration is one where the pass fires on ninetriangles (-d alone does not).
  if (infomap::test::testEngineFlags().find("--columnar") == std::string::npos)
    return;
  const std::string treePath = "columnar_dissolve_roundtrip.tree";
  // The last entry runs five trials: the winner is then usually not the last trial, so
  // the pass seeds a stack from the best tree and materializes it before splicing,
  // rather than working on the last trial's own stack as the single-trial runs do.
  for (const std::string flags : { infomap::test::defaultFlags(""), infomap::test::defaultFlags("--entropy-corrected"), infomap::test::defaultFlags("-d --entropy-corrected"), infomap::test::defaultFlags("--markov-time 0.8"), infomap::test::withTestEngine("--seed 123 --num-trials 5 --silent") }) {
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

TEST_CASE("Columnar dissolve keeps the top modules and their charge under --preferred-number-of-modules (#1068) [fast][core][partition][columnar][columnar-contract]")
{
  // The |K - K_pref| penalty prices the number of top modules, so the dissolve spares
  // them and dissolves below. Two disjoint, identical copies of ninetriangles: one top
  // module would cost exactly the bit the bias saves (one bit to name the copy), so the
  // top stays at two modules and K_pref = 1 charges the root 1 bit. The pass stamps
  // the kept nodes from its own terms: without that bit in the root's stamp the per-node
  // codelengths sum to 1 bit under the reported codelength.
  if (infomap::test::testEngineFlags().find("--columnar") == std::string::npos)
    return;
  InfomapWrapper im(infomap::test::defaultFlags("--preferred-number-of-modules 1"));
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

TEST_CASE("Columnar --preferred-number-of-modules merges modules across connected components (#1407) [fast][core][partition][columnar][columnar-contract]")
{
  // Six disjoint triangles: no link joins two of them, so a move loop that offers only
  // the modules of a unit's neighbours keeps every module inside one triangle, and the
  // search stopped at six top modules, a bit above K_pref for each. A unit without
  // links is now offered the modules of the next units in the sweep, so the bias can
  // merge components, as OO's random moves let it. Both engines then give the same
  // codelengths. Not checkRunSanity: with no flow between the top modules the index
  // codelength rounds to -1.5e-15 on both engines (#1416).
  if (infomap::test::testEngineFlags().find("--columnar") == std::string::npos)
    return;
  // Not a structured binding: CAPTURE takes it into a lambda, which clang rejects under
  // OpenMP (the TSan job), and master builds as C++14 (#1404).
  for (const auto& run : {std::pair<std::string, double>{"--two-level", 3.169925001442311}, {"", 1.5849625007211543}}) {
    const std::string& search = run.first;
    const double expected = run.second;
    CAPTURE(search);
    InfomapWrapper im(infomap::test::defaultFlags(search + " --preferred-number-of-modules 2"));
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

TEST_CASE("Columnar level split seeds its piece move loop with ids it has slots for (#1375) [fast][core][partition][columnar][columnar-contract]")
{
  // splitLevelModules recombines a level's pieces in a move loop with one module slot per
  // piece, seeded at each piece's level-(k+1) module. A module emptied by an earlier split
  // used to keep its id there, so a seed id could reach the piece count, and moveUnit wrote
  // past every per-module array: aucs.net under -C -N10 corrupted the heap. The stack now
  // drops an emptied module. These 34 of its links empty one; the sanitizer job reports
  // the overrun if the drop goes.
  const std::string network = "columnar_split_seed_1375.net";
  {
    std::ofstream out(network);
    out << "*Intra\n"
        << "4 15 16 1\n5 15 16 1\n1 15 24 1\n2 15 24 1\n5 15 24 1\n4 15 35 1\n"
        << "1 15 54 1\n2 15 54 1\n2 15 55 1\n4 15 55 1\n4 16 59 1\n5 17 58 1\n"
        << "2 24 15 1\n5 24 15 1\n2 51 32 1\n2 51 35 1\n4 51 35 1\n5 51 35 1\n"
        << "4 51 46 1\n4 51 48 1\n5 51 48 1\n5 51 44 1\n2 51 55 1\n4 52 48 1\n"
        << "5 52 48 1\n4 52 58 1\n5 52 58 1\n1 61 15 1\n5 61 15 1\n4 61 16 1\n"
        << "5 61 16 1\n3 61 24 1\n4 61 24 1\n1 61 38 1\n";
  }
  const long long before = infomap::columnar::g_hSplitDroppedModules.load();
  InfomapWrapper im(infomap::test::defaultFlags("--columnar --num-trials 10 --seed 1"));
  im.readInputData(network);
  im.run();
  std::remove(network.c_str());
  infomap::test::checkRunSanity(im);
  // Without an emptied module the test no longer covers #1375: a search change that moves
  // this input off the path needs a new input, not a pass.
  CHECK(infomap::columnar::g_hSplitDroppedModules.load() > before);
}

TEST_CASE("Cluster-data clu fixture initializes a two-level partition [fast][core][partition][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_two_modules.clu"), false);

  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 2);
  CHECK(im.numLevels() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });

  im.run();

  infomap::test::checkRunSanity(im);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("The modules of each level are numbered in the order of the tree, also with modules of different depth [fast][core][partition]")
{
  const std::string path = "modules_of_different_depth.tree";
  {
    std::ofstream out(path);
    out << "1:1:1:1 0 \"a\" 1\n1:1:1:2 0 \"b\" 2\n1:1:2:1 0 \"c\" 3\n1:2:1 0 \"d\" 4\n2:1 0 \"e\" 5\n2:2 0 \"f\" 6\n3:1:1 0 \"g\" 7\n3:2:1 0 \"h\" 8\n";
  }
  InfomapWrapper im(infomap::test::defaultFlags());
  for (unsigned int i = 1; i <= 8; ++i)
    im.addLink(i, i % 8 + 1);
  im.m_search.initNetwork(im.network());
  initPartitionFromFile(im, path, false);
  std::remove(path.c_str());

  const std::map<unsigned int, std::vector<unsigned int>> expected = {
    { 1, { 1, 1, 1 } },
    { 2, { 1, 1, 1 } },
    { 3, { 1, 1, 2 } },
    { 4, { 1, 2, 3 } },
    { 5, { 2, 3, 4 } },
    { 6, { 2, 3, 4 } },
    { 7, { 3, 4, 5 } },
    { 8, { 3, 5, 6 } },
  };
  CHECK(im.getMultilevelModules(false) == expected);
}

TEST_CASE("Tree cluster-data fixture initializes a multi-level tree [fast][core][partition][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_three_level.tree"), false);

  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 2);
  CHECK(im.numLevels() == 3);
  const auto modules = im.getMultilevelModules(false);
  CHECK(modules.size() == 6);
  CHECK(modules.at(1).size() == 2);
  CHECK(modules.at(2).size() == 2);
  CHECK(modules.at(3).size() == 2);
  CHECK(modules.at(4).size() == 2);
  CHECK(modules.at(5).size() == 2);
  CHECK(modules.at(6).size() == 2);
  CHECK(modules.at(1).at(0) == modules.at(2).at(0));
  CHECK(modules.at(2).at(0) == modules.at(3).at(0));
  CHECK(modules.at(4).at(0) == modules.at(5).at(0));
  CHECK(modules.at(5).at(0) == modules.at(6).at(0));
  CHECK(modules.at(1).at(0) != modules.at(4).at(0));
  CHECK(modules.at(1).at(1) == modules.at(2).at(1));
  CHECK(modules.at(2).at(1) == modules.at(3).at(1));
  CHECK(modules.at(4).at(1) == modules.at(5).at(1));
  CHECK(modules.at(5).at(1) == modules.at(6).at(1));

  im.run();

  infomap::test::checkRunSanity(im);
}

TEST_CASE("A physical traversal leaves the engine's tree untouched [fast][core][partition][tree]")
{
  // InfomapIteratorPhysical stores InfoNode *copies* of live leaves, and InfoNode's copy
  // constructor takes the sibling pointers verbatim while ~InfoNode unlinks through them.
  // Destroying those copies therefore wrote into the engine's own nodes on a traversal
  // documented as read-only -- and into freed memory if a position outlived the engine
  // (#900).
  auto im = infomap::test::makeRunningInfomap([&](InfomapWrapper& infomap) {
    infomap.readInputData(infomap::test::repoPath("test/fixtures/networks/states.net"));
  });

  struct Links {
    const infomap::InfoNode* previous;
    const infomap::InfoNode* next;
    const infomap::InfoNode* parent;
    const infomap::InfoNode* firstChild;
  };
  std::map<unsigned int, Links> before;
  for (auto it = im->iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& node = *it;
    before[node.stateId] = { node.previous(), node.next(), node.parent(), node.firstChild() };
  }
  REQUIRE(before.size() == 6);

  {
    // A full physical walk, and positions kept past the end of it.
    std::vector<infomap::InfomapIterator> kept;
    for (auto it = im->iterTreePhysical(); !it.isEnd(); ++it)
      kept.push_back(it.copy());
    CHECK(kept.size() > 0);
    // Every kept position still resolves, and resolves to what it did when it was taken,
    // rather than pointing into storage the source iterator dropped when it left the leaf
    // module. Reading the values matters: a dangling pointer is still non-null, so only
    // the sanitizer or the value catches it.
    std::vector<unsigned int> keptPhysicalIds;
    for (const auto& position : kept) {
      REQUIRE(position.current() != nullptr);
      if (position.current()->isLeaf())
        keptPhysicalIds.push_back(position.current()->physicalId);
    }
    CHECK(keptPhysicalIds == std::vector<unsigned int> { 1, 2, 3, 1, 4, 5 });
  }

  for (auto it = im->iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& node = *it;
    const auto& links = before.at(node.stateId);
    CHECK(node.previous() == links.previous);
    CHECK(node.next() == links.next);
    CHECK(node.parent() == links.parent);
    CHECK(node.firstChild() == links.firstChild);
  }
}

TEST_CASE("A physical tree that cannot express the partition says so [fast][core][partition][parser]")
{
  // A physical .tree has one row per (module, physical node) and no state ids, so when a
  // physical node's states sit in different modules the file cannot say which state went
  // where. The reader pairs ascending state ids against file order, which is a guess: on
  // examples/networks/multilayer.net the partition comes back at 3.71206 bits against the
  // 2.01141 that was written. The guess stays -- the information is not in the file -- but
  // it is no longer silent (#908).
  const std::string physicalTree = "physical_roundtrip.tree";
  const std::string statesTree = "physical_roundtrip_states.tree";
  std::remove(physicalTree.c_str());
  std::remove(statesTree.c_str());

  {
    InfomapWrapper writer(infomap::test::defaultFlags("--seed 1"));
    writer.readInputData(infomap::test::repoPath("examples/networks/multilayer.net"));
    writer.run();
    infomap::writeTree(writer.result(), physicalTree, false);
    infomap::writeTree(writer.result(), statesTree, true);
  }

  auto warningsWhenReading = [](const std::string& clusterFile) {
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      // Not defaultFlags: it carries --silent, which mutes the very warning under test.
      InfomapWrapper reader("--seed 123 --num-trials 1 --no-file-output --no-infomap --cluster-data " + clusterFile);
      reader.readInputData(infomap::test::repoPath("examples/networks/multilayer.net"));
      reader.run();
    }
    return captured.str();
  };

  const auto physicalOutput = warningsWhenReading(physicalTree);
  CHECK(physicalOutput.find("split across modules") != std::string::npos);
  // Singular, since exactly one physical node is split here.
  CHECK(physicalOutput.find("1 physical node has its") != std::string::npos);

  // The states tree carries the state ids, so it round-trips and must stay quiet.
  const auto statesOutput = warningsWhenReading(statesTree);
  CHECK(statesOutput.find("split across modules") == std::string::npos);

  std::remove(physicalTree.c_str());
  std::remove(statesTree.c_str());
}

TEST_CASE("A physical clu whose ids repeat says so [fast][core][partition][parser]")
{
  // The clu twin of the physical-tree case above. A physical .clu has one row per
  // (physical node, module) pair, so overlapping modules make its node ids repeat,
  // and the reader keeps whichever row it saw last. Unlike a tree row, a clu row
  // carries no path to pair with a state id, so nothing can be recovered -- but it
  // used to be silent, and a codelength off by bits reads as a real objective
  // difference rather than a misread file (#1039).
  //
  // A *state* network on purpose, not a multilayer one: the multilayer clu reader
  // demands node_id and layer_id columns that a physical clu does not carry, so it
  // already fails loudly ("Couldn't parse node key"). The silent path is this one.
  const std::string physicalClu = "physical_roundtrip.clu";
  const std::string statesClu = "physical_roundtrip_states.clu";
  std::remove(physicalClu.c_str());
  std::remove(statesClu.c_str());

  {
    InfomapWrapper writer(infomap::test::defaultFlags("--seed 1"));
    writer.readInputData(infomap::test::repoPath("examples/networks/states.net"));
    writer.run();
    infomap::writeClu(writer.result(), physicalClu, false, 1);
    infomap::writeClu(writer.result(), statesClu, true, 1);
  }

  auto warningsWhenReading = [](const std::string& clusterFile) {
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      // Not defaultFlags: it carries --silent, which mutes the very warning under test.
      InfomapWrapper reader("--seed 123 --num-trials 1 --no-file-output --no-infomap --cluster-data " + clusterFile);
      reader.readInputData(infomap::test::repoPath("examples/networks/states.net"));
      reader.run();
    }
    return captured.str();
  };

  const auto physicalOutput = warningsWhenReading(physicalClu);
  CHECK(physicalOutput.find("more than once") != std::string::npos);
  // Singular, since exactly one physical node repeats here.
  CHECK(physicalOutput.find("1 node id appears") != std::string::npos);
  // The message has to name the file to use instead, or it only says "wrong".
  CHECK(physicalOutput.find("_states.clu") != std::string::npos);

  // The state clu is a partition of the network that was searched, so it must stay quiet.
  const auto statesOutput = warningsWhenReading(statesClu);
  CHECK(statesOutput.find("more than once") == std::string::npos);

  std::remove(physicalClu.c_str());
  std::remove(statesClu.c_str());
}

TEST_CASE("Cluster output of multilayer and state networks reads back [fast][core][partition][parser]")
{
  // Every cluster file a run writes reads back as --cluster-data to the codelength it
  // was written with. On a higher-order run the physical files are lossy by
  // construction (the two cases above), so only the state files are held to it there.
  // intra_identity_states.net is multilayer input that runs first-order: the writers
  // left out the layer id column and the reader demanded it (#1273).
  const std::vector<std::string> networks = {
    "test/fixtures/networks/intra_identity_states.net",
    "test/fixtures/networks/intra_inter.net",
    "test/fixtures/networks/multilayer.net",
    "test/fixtures/networks/states.net",
    "test/fixtures/networks/states_flow.net",
    "examples/networks/multilayer.net",
    "examples/networks/multilayer_intra.net",
    "examples/networks/multilayer_intra_inter.net",
    "examples/networks/states.net",
  };

  for (const auto& network : networks) {
    CAPTURE(network);
    const auto networkPath = infomap::test::repoPath(network);
    const std::string physicalClu = "roundtrip_1273.clu";
    const std::string statesClu = "roundtrip_1273_states.clu";
    const std::string physicalTree = "roundtrip_1273.tree";
    const std::string statesTree = "roundtrip_1273_states.tree";

    double written = 0.0;
    bool higherOrder = false;
    {
      InfomapWrapper writer(infomap::test::defaultFlags("--seed 1"));
      writer.readInputData(networkPath);
      writer.run();
      written = writer.codelength();
      higherOrder = writer.getConfig().haveMemory();
      infomap::writeClu(writer.result(), physicalClu, false, 1);
      infomap::writeClu(writer.result(), statesClu, true, 1);
      infomap::writeTree(writer.result(), physicalTree, false);
      infomap::writeTree(writer.result(), statesTree, true);
    }

    std::vector<std::string> files = { statesClu, statesTree };
    if (!higherOrder) {
      files.push_back(physicalClu);
      files.push_back(physicalTree);
    }

    for (const auto& file : files) {
      CAPTURE(file);
      InfomapWrapper reader(infomap::test::defaultFlags("--no-infomap --cluster-data " + file));
      reader.readInputData(networkPath);
      CHECK_NOTHROW(reader.run());
      CHECK(reader.codelength() == doctest::Approx(written).epsilon(1e-9));
    }

    for (const auto& file : { physicalClu, statesClu, physicalTree, statesTree })
      std::remove(file.c_str());
  }
}

TEST_CASE("Duplicate clu ids are reported for a first-order network too [fast][core][partition][parser]")
{
  // Nothing higher-order about a repeated id: a hand-written or concatenated clu can
  // carry one, and the reader discards assignments just the same. The advice differs,
  // since there is no `_states.clu` to point at.
  const std::string duplicateClu = "duplicate_ids.clu";
  {
    std::ofstream out(duplicateClu);
    out << "# node_id module\n1 1\n2 1\n3 2\n3 3\n4 2\n5 3\n6 3\n";
  }

  std::ostringstream captured;
  {
    infomap::test::ScopedLogCapture capture(captured);
    InfomapWrapper reader("--seed 123 --num-trials 1 --no-file-output --no-infomap --cluster-data " + duplicateClu);
    reader.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
    reader.run();
  }

  const auto output = captured.str();
  CHECK(output.find("1 node id appears more than once") != std::string::npos);
  CHECK(output.find("1 repeated row, 1 of which changed an id's module") != std::string::npos);
  CHECK(output.find("node 3 alone has 2 rows") != std::string::npos);
  // The higher-order advice would be wrong here; this network has no state clu.
  CHECK(output.find("_states.clu") == std::string::npos);

  std::remove(duplicateClu.c_str());
}

TEST_CASE("A clu that repeats a row verbatim is not reported as a changed partition [fast][core][partition][parser]")
{
  // A repeated id whose module agrees replaces nothing, and the reader ends up with
  // exactly the partition the file describes -- so the warning must not claim the
  // codelength is for something else. Worth a line anyway, since a clu file is
  // meant to have one row per node.
  const std::string sameModuleClu = "duplicate_same_module.clu";
  {
    std::ofstream out(sameModuleClu);
    out << "# node_id module\n1 1\n2 1\n3 2\n3 2\n4 2\n5 3\n6 3\n";
  }

  std::ostringstream captured;
  {
    infomap::test::ScopedLogCapture capture(captured);
    InfomapWrapper reader("--seed 123 --num-trials 1 --no-file-output --no-infomap --cluster-data " + sameModuleClu);
    reader.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
    reader.run();
  }

  const auto output = captured.str();
  CHECK(output.find("every repeat gives the same module") != std::string::npos);
  CHECK(output.find("The partition is unaffected") != std::string::npos);
  // None of the claims that only hold when a module actually changed.
  CHECK(output.find("changed an id's module") == std::string::npos);
  CHECK(output.find("not for the one in the file") == std::string::npos);

  std::remove(sameModuleClu.c_str());
}

TEST_CASE("A clu mixing a verbatim repeat with a conflicting one counts both [fast][core][partition][parser]")
{
  // The leading counts are totals, not the conflicting subset: reporting only the
  // conflicts undercounts what the sentence claims to summarize. And the example id
  // has to name a conflicting id, or the warning talks about changed modules while
  // pointing at the harmless repeat -- node 2 repeats its row verbatim and has as
  // many rows as node 3, which is the one that changes module.
  const std::string mixedClu = "duplicate_mixed.clu";
  {
    std::ofstream out(mixedClu);
    out << "# node_id module\n1 1\n2 1\n2 1\n3 2\n3 3\n4 2\n5 3\n6 3\n";
  }

  std::ostringstream captured;
  {
    infomap::test::ScopedLogCapture capture(captured);
    InfomapWrapper reader("--seed 123 --num-trials 1 --no-file-output --no-infomap --cluster-data " + mixedClu);
    reader.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
    reader.run();
  }

  const auto output = captured.str();
  CHECK(output.find("2 node ids appear more than once") != std::string::npos);
  CHECK(output.find("2 repeated rows, 1 of which changed an id's module") != std::string::npos);
  CHECK(output.find("node 3 alone has 2 rows") != std::string::npos);
  CHECK(output.find("node 2 alone") == std::string::npos);

  std::remove(mixedClu.c_str());
}

TEST_CASE("The duplicate-clu report survives the trial loop and parallel trials [fast][core][partition][parser][threads]")
{
  // The report used to sit in initPartition, which runs per trial: ten warnings on
  // a serial -N10, and none at all under --parallel-trials, where every worker's
  // initTrialPartition is wrapped in Log::ScopedMute. It is now emitted once on the
  // main instance before any trial starts.
  const std::string duplicateClu = "duplicate_trials.clu";
  {
    std::ofstream out(duplicateClu);
    out << "# node_id module\n1 1\n2 1\n3 2\n3 3\n4 2\n5 3\n6 3\n";
  }

  const auto warningCount = [&duplicateClu](const std::string& extraFlags) {
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      InfomapWrapper reader("--seed 123 --no-file-output --two-level --cluster-data " + duplicateClu + " " + extraFlags);
      reader.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
      reader.run();
    }
    const auto output = captured.str();
    unsigned int count = 0;
    for (std::size_t at = output.find("more than once"); at != std::string::npos;
         at = output.find("more than once", at + 1)) {
      ++count;
    }
    return count;
  };

  CHECK(warningCount("--num-trials 1") == 1);
  CHECK(warningCount("--num-trials 10") == 1);
  CHECK(warningCount("--num-trials 10 --parallel-trials") == 1);

  std::remove(duplicateClu.c_str());
}

// A partition set in memory is the same rows a clu file gives and goes through the same
// resolution against the network: the same modules and codelength, the same rule for a
// repeated node (the last row wins), and the same warning, once per run. Under
// --parallel-trials the workers start from the run's one resolved partition.
TEST_CASE("An initial partition set in memory resolves like the same clu file [fast][core][partition]")
{
  const std::string clu = "memory_vs_file.clu";
  {
    std::ofstream out(clu);
    out << "# node_id module\n1 1\n2 1\n3 2\n3 3\n4 2\n5 3\n6 3\n";
  }
  const std::vector<unsigned int> nodeIds { 1, 2, 3, 3, 4, 5, 6 };
  const std::vector<unsigned int> moduleIds { 1, 1, 2, 3, 2, 3, 3 };

  struct Outcome {
    double codelength = 0.0;
    std::map<unsigned int, unsigned int> modules;
    std::string output;
  };
  const auto run = [&](const std::string& flags, bool fromFile) {
    Outcome outcome;
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      InfomapWrapper im("--seed 123 --no-file-output --no-infomap " + flags + (fromFile ? " --cluster-data " + clu : std::string()));
      im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
      if (!fromFile)
        im.setInitialPartition(nodeIds, moduleIds);
      im.run();
      outcome.codelength = im.codelength();
      outcome.modules = im.getModules();
    }
    outcome.output = captured.str();
    return outcome;
  };
  const auto countOf = [](const std::string& output, const std::string& text) {
    unsigned int count = 0;
    for (auto at = output.find(text); at != std::string::npos; at = output.find(text, at + 1))
      ++count;
    return count;
  };

  const auto fromFile = run("--num-trials 3", true);
  CHECK(countOf(fromFile.output, "1 node id appears more than once in '" + clu + "'") == 1);

  for (const std::string flags : { "--num-trials 3", "--num-trials 4 --parallel-trials" }) {
    CAPTURE(flags);
    const auto inMemory = run(flags, false);
    CHECK(inMemory.codelength == doctest::Approx(fromFile.codelength).epsilon(1e-12));
    CHECK(inMemory.modules == fromFile.modules);
    // Node 3's last row puts it with 5 and 6.
    CHECK(inMemory.modules.at(3) == inMemory.modules.at(5));
    CHECK(countOf(inMemory.output, "1 node id appears more than once in the initial partition") == 1);
  }
  std::remove(clu.c_str());
}

TEST_CASE("The initial partition arrays round-trip and must have equal length [fast][core][partition]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.setInitialPartition({ 3, 1, 2 }, { 0, 0, 1 });
  CHECK(im.getInitialPartitionNodeIds() == std::vector<unsigned int> { 3, 1, 2 });
  CHECK(im.getInitialPartitionModuleIds() == std::vector<unsigned int> { 0, 0, 1 });
  CHECK(im.getInitialPartitionLayerIds().empty());

  CHECK_THROWS_AS(im.setInitialPartition({ 1, 2 }, { 0 }), std::invalid_argument);
  CHECK_THROWS_AS(im.setMultilayerInitialPartition({ 1 }, { 1, 2 }, { 0, 0 }), std::invalid_argument);
  // A rejected call leaves the partition as it was.
  CHECK(im.getInitialPartitionNodeIds() == std::vector<unsigned int> { 3, 1, 2 });

  im.setMultilayerInitialPartition({ 1, 2 }, { 5, 5 }, { 0, 1 });
  CHECK(im.getInitialPartitionLayerIds() == std::vector<unsigned int> { 1, 2 });
  CHECK(im.getInitialPartitionNodeIds() == std::vector<unsigned int> { 5, 5 });

  im.setInitialPartition({}, {});
  CHECK(im.initialPartition().empty());
  CHECK(im.getInitialPartitionLayerIds().empty());
}

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
// The nodeId -> moduleId map API stays for C++ callers until the next major release,
// as an adapter over the rows.
TEST_CASE("The deprecated map form of the initial partition converts to and from the rows [fast][core][partition]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  const std::map<unsigned int, unsigned int> partition { { 1, 1 }, { 2, 1 }, { 3, 2 } };
  im.setInitialPartition(partition);
  CHECK(im.getInitialPartitionNodeIds() == std::vector<unsigned int> { 1, 2, 3 });
  CHECK(im.getInitialPartitionModuleIds() == std::vector<unsigned int> { 1, 1, 2 });
  CHECK(im.getInitialPartition() == partition);

  // As before the rows: the map form of a multilayer partition is empty.
  im.setMultilayerInitialPartition({ 1 }, { 1 }, { 0 });
  CHECK(im.getInitialPartition().empty());
}
#if defined(_MSC_VER)
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif

TEST_CASE("The super consolidation log reports an index codelength [fast][core][partition]")
{
  // #837: the line said "index codelength X -> Y" but Y was text::stringify(*this) --
  // the whole objective over the module network after the flat initPartition just
  // above it. A correctly computed but different quantity, so the arrow compared an
  // index codelength against a full one and landed on a value larger than the
  // codelength the next line announces. On examples/networks/ninetriangles.net it
  // read `0.93613 -> 0.0990602 + 3.74245 = 3.84151` against a result of 3.8415.
  //
  // Asserted as the invariant rather than on the numbers: the value the arrow lands
  // on has to be the super index codelength, which the "found N super modules" line
  // prints as its own first term.
  std::ostringstream captured;
  {
    infomap::test::ScopedLogCapture capture(captured);
    InfomapWrapper im("--seed 123 --num-trials 1 --no-file-output --verbose --verbose");
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
  }

  const std::string haystack = captured.str();

  std::smatch found;
  REQUIRE(std::regex_search(haystack, found, std::regex(R"(found \d+ super modules, codelength ([0-9.e+-]+) \+)")));
  const auto superIndexCodelength = found[1].str();

  // The whole line, so the assertion can see what follows the arrow as well as the
  // value it lands on. The old format's stringify(*this) *began* with the same index
  // codelength and then continued " + <module> = <total>", so matching only the
  // first number after the arrow passes on both formats and proves nothing.
  std::smatch consolidated;
  REQUIRE(std::regex_search(haystack, consolidated, std::regex(R"(super: consolidated \d+ modules, index codelength [^\n]*)")));
  const auto line = consolidated[0].str();

  INFO("super index=" << superIndexCodelength << " line: " << line);
  CHECK(line.find(superIndexCodelength) != std::string::npos);
  // An index codelength is one number. A sum is the other quantity.
  CHECK(line.find(" = ") == std::string::npos);
}

TEST_CASE("A zero codelength prints 0% compression, not nan% [fast][core][partition][output]")
{
  // #1234: two disconnected directed pairs give codelength 0, and the recursive
  // partition divided by it for the compression in its summary line, which read
  // "Recursive nan% -> 2 levels". The sanitizer build traps on that division too.
  std::ostringstream captured;
  double codelength = -1;
  {
    infomap::test::ScopedLogCapture capture(captured);
    InfomapWrapper im("--seed 123 --num-trials 1 --no-file-output --directed");
    im.addLink(1, 2);
    im.addLink(3, 4);
    im.run();
    codelength = im.codelength();
  }

  const std::string haystack = captured.str();
  INFO(haystack);
  CHECK(codelength == doctest::Approx(0.0));
  CHECK(haystack.find("nan") == std::string::npos);
  CHECK(std::regex_search(haystack, std::regex(R"(Recursive\s+0% )")));
}

TEST_CASE("Mixed-depth cluster data is rejected instead of crashing [fast][core][partition][parser]")
{
  // A module with both a leaf and a sub-module as children used to segfault: the
  // per-level aggregation read the first child, concluded "these are modules", and then
  // recursed into the leaf, dereferencing its null firstChild. Reordering the same
  // partition's rows gave the same tree two different codelengths instead (#898).
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  try {
    initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_mixed_depth.tree"), false);
    FAIL("expected mixed-depth cluster data to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    const std::string message(e.what());
    CHECK(message.find("mixes depths") != std::string::npos);
    // The offending module has to be named, or the user cannot find it in the file.
    CHECK(message.find("module 1") != std::string::npos);
  }
}

TEST_CASE("A result has the number of levels of the tree it was made from [fast][core][partition]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--two-level"));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.run();
  const auto result = im.result();
  CHECK(result.numLevels() == im.maxTreeDepth());
  CHECK(result.numLevels() == 2);

  im.run("--no-infomap");
  CHECK(im.result().numLevels() == im.maxTreeDepth());
  CHECK(im.result().numLevels() == 1);
}

TEST_CASE("Mixed-depth cluster data is accepted under --two-level [fast][core][partition][parser]")
{
  // The rejection above tells the user to pass --two-level, which keeps only each node's
  // top-level module. The shape check ran before that collapse, so --two-level got the
  // same error (#1469).
  InfomapWrapper im(infomap::test::defaultFlags("--two-level"));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_mixed_depth.tree"), false);

  CHECK(im.numTopModules() == 2);
  CHECK(im.maxTreeDepth() == 2);

  InfomapWrapper cli(infomap::test::defaultFlags(
    "--two-level --no-infomap --cluster-data " + infomap::test::clusterFixturePath("twotriangles_mixed_depth.tree")));
  cli.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  cli.run();
  CHECK(cli.numTopModules() == 2);
  CHECK(cli.codelength() > 0.0);
}

namespace {

double scoreTreeFixture(const std::string& cluster)
{
  InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --cluster-data " + infomap::test::clusterFixturePath(cluster)));
  im.readInputData(infomap::test::networkFixturePath("twotriangles_flow.net"));
  im.run();
  return im.codelength();
}

} // namespace

TEST_CASE("A bare top-level tree row is a module of one node [fast][core][partition][parser]")
{
  // `2 0.15 "A" 1` names a top-level slot without saying what is in it, and its two
  // readings are different partitions: the root's second child IS the leaf A, or module 2
  // with the child index left off. The reader completes it to `2:1`, so every spelling of
  // the partition scores alike and row order cannot matter (#1067).
  //
  // Both numbers are the object-oriented scorer's, and their difference is one codebook:
  // A's flow is 0.15 and all of it crosses the module boundary, so the module of one node
  // costs (0.15 + 0.15) * H(1/2, 1/2) = 0.3 bits. The root's own codebook is 0.3 bits
  // either way -- it codes A's slot at rate 0.15 whether that slot is a node visit or a
  // module entry -- which is why the old leaf-under-the-root reading came out exactly one
  // codebook cheap at 2.714170945.
  const double explicitModule = scoreTreeFixture("twotriangles_top_level_leaf_module.tree");
  CHECK(explicitModule == doctest::Approx(3.014170945).epsilon(1e-9));
  CHECK(scoreTreeFixture("twotriangles_top_level_leaf.tree") == doctest::Approx(explicitModule).epsilon(1e-12));
  CHECK(scoreTreeFixture("twotriangles_top_level_leaf_first.tree") == doctest::Approx(explicitModule).epsilon(1e-12));

  // The shape behind the number: the root's children are all modules, whichever row came
  // first. haveModules() tests the root's FIRST child alone, so a bare row sorting first
  // used to answer "no modules" for the whole file and score the leaf network instead.
  for (const auto* fixture : { "twotriangles_top_level_leaf.tree", "twotriangles_top_level_leaf_first.tree" }) {
    InfomapWrapper im(infomap::test::defaultFlags());
    im.readInputData(infomap::test::networkFixturePath("twotriangles_flow.net"));
    im.m_search.initNetwork(im.network());
    initPartitionFromFile(im, infomap::test::clusterFixturePath(fixture), false);

    CHECK(im.numTopModules() == 2);
    CHECK(im.maxTreeDepth() == 3);
    for (const auto& child : im.root()) {
      CHECK_FALSE(child.isLeaf());
    }
  }
}

TEST_CASE("A tree of bare rows only keeps its one module per node [fast][core][partition][parser]")
{
  // Completing the paths must not disturb a file that is flat to begin with: initTree
  // takes its `maxDepth == 2` shortcut for both spellings and reads the top-level id as
  // the module, so the six one-node modules are the same six either way.
  CHECK(scoreTreeFixture("twotriangles_all_bare.tree") == doctest::Approx(4.470950594).epsilon(1e-9));

  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::networkFixturePath("twotriangles_flow.net"));
  im.m_search.initNetwork(im.network());
  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_all_bare.tree"), false);

  CHECK(im.numTopModules() == 6);
  CHECK(im.maxTreeDepth() == 2);
}

TEST_CASE("A bare top-level row colliding with a sub-module is rejected [fast][core][partition][parser]")
{
  // Completing `2` to `2:1` puts a leaf and a sub-module side by side under module 2,
  // which is the shape that has no defined codelength and is refused (#898). The bare
  // spelling used to slip past that check by being in no module at all.
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::networkFixturePath("twotriangles_flow.net"));
  im.m_search.initNetwork(im.network());

  try {
    initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_top_level_leaf_conflict.tree"), false);
    FAIL("expected a bare row under a module with sub-modules to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    const std::string message(e.what());
    CHECK(message.find("mixes depths") != std::string::npos);
    CHECK(message.find("module 2") != std::string::npos);
  }
}

TEST_CASE("A two-level search from a deeper tree keeps its top level [fast][core][partition]")
{
  // --two-level with a deeper cluster tree reported codelength 0 on a tree that still
  // had sub-modules in it, or aborted with "fineTune() called but numLevels != 2" once
  // the tuning loop was allowed to run (#898). Both are gone: the supplied tree's top
  // level becomes the starting partition, which is what --two-level means.
  InfomapWrapper im(infomap::test::defaultFlags("--two-level"));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_three_level.tree"), false);

  CHECK(im.numLevels() == 2);
  CHECK(im.maxTreeDepth() == 2);
  CHECK(im.numTopModules() == 2);

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.codelength() > 0.0);
  CHECK(im.maxTreeDepth() == 2);
}

TEST_CASE("removeSubModules flattens a ragged tree whose shallow branch comes first [fast][core][partition][tree]")
{
  // The old numLevels() followed the firstChild chain only (that walk is now the private
  // depthOfFirstLeaf), so with the shallow branch first it reported 2 for a three-level
  // tree and the old `while (numLevels() > 2)` loop did nothing at all -- leaving
  // sub-modules in place for calcCodelengthOnTree to score as if they were not there
  // (#898).
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());
  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_ragged_branches.tree"), false);

  // The fixture's shape, pinned so an edit to it cannot silently stop exercising this:
  // three deep, with the SHALLOW branch first. Root's leftmost top module ends at depth
  // 2 while another branch runs to 3, which is what made the leftmost-branch walk report
  // 2 for a three-level tree.
  REQUIRE(im.maxTreeDepth() == 3);
  REQUIRE(im.numLevels() == im.maxTreeDepth());
  const infomap::InfoNode* firstTopModule = im.root().firstChild();
  REQUIRE(firstTopModule != nullptr);
  REQUIRE(firstTopModule->firstChild() != nullptr);
  REQUIRE(firstTopModule->firstChild()->isLeaf());

  im.m_search.removeSubModules();

  CHECK(im.maxTreeDepth() == 2);
  unsigned int numModules = 0;
  for (auto& module : im.root()) {
    ++numModules;
    for (auto& child : module) {
      CHECK(child.isLeaf());
    }
  }
  CHECK(numModules == 2);
}

TEST_CASE("Fast hierarchical fine-tuning survives a ragged cluster-data tree [fast][core][partition][tree]")
{
  // -F fine-tunes each module of leaf modules on its own. It picked those modules by
  // their first child alone, so on a ragged tree it also took a module whose first child
  // is a leaf module but whose other children are deeper modules or a lone leaf, sized
  // its buffers from the children's degrees and wrote past them collecting the leaves
  // (#1216). The deep-branch-first shape never reached that and is the control.
  const std::string header = "# path flow name node_id\n";
  const std::vector<std::pair<std::string, std::string>> shapes = {
    { "ragged_branches", infomap::test::readTextFile(infomap::test::clusterFixturePath("twotriangles_ragged_branches.tree")) },
    { "top_level_leaf_first", infomap::test::readTextFile(infomap::test::clusterFixturePath("twotriangles_top_level_leaf_first.tree")) },
    { "deep_branch_first", header + "1:1:1 0.1 \"A\" 1\n1:1:2 0.1 \"B\" 2\n1:2:1 0.1 \"C\" 3\n2:1 0.1 \"D\" 4\n2:2 0.1 \"E\" 5\n2:3 0.1 \"F\" 6\n" },
    { "two_bare_rows_first", header + "1 0.1 \"A\" 1\n2 0.1 \"B\" 2\n3:1:1 0.1 \"C\" 3\n3:1:2 0.1 \"D\" 4\n3:2:1 0.1 \"E\" 5\n3:2:2 0.1 \"F\" 6\n" },
    { "four_levels_shallow_first", header + "1:1 0.1 \"A\" 1\n1:2 0.1 \"B\" 2\n2:1:1:1 0.1 \"C\" 3\n2:1:1:2 0.1 \"D\" 4\n2:2:1 0.1 \"E\" 5\n2:2:2 0.1 \"F\" 6\n" },
    { "ragged_inside_top_module", header + "1:1:1 0.1 \"A\" 1\n1:1:2 0.1 \"B\" 2\n1:2:1:1 0.1 \"C\" 3\n1:2:1:2 0.1 \"D\" 4\n1:2:2:1 0.1 \"E\" 5\n2:1:1 0.1 \"F\" 6\n" },
  };

  for (const auto& shape : shapes) {
    CAPTURE(shape.first);
    const std::string seedPath = "fast_hierarchical_" + shape.first + ".tree";
    const std::string resultPath = "fast_hierarchical_" + shape.first + "_result.tree";
    {
      std::ofstream out(seedPath.c_str());
      out << shape.second;
    }

    double codelength = 0.0;
    {
      InfomapWrapper im(infomap::test::defaultFlags("--seed 1 -F --cluster-data " + seedPath));
      im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
      im.run();
      infomap::test::checkRunSanity(im);
      codelength = im.codelength();
      infomap::writeTree(im.result(), resultPath, false);
    }

    // The tree it returns has the codelength it reports.
    InfomapWrapper reader(infomap::test::defaultFlags("--no-infomap --cluster-data " + resultPath));
    reader.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
    reader.run();
    infomap::test::checkApproxCodelength(reader.codelength(), codelength, 1e-9);

    std::remove(seedPath.c_str());
    std::remove(resultPath.c_str());
  }
}

TEST_CASE("Fast hierarchical search reports the codelength of the tree it returns [fast][core][partition][tree]")
{
  // -F fine-tunes the modules of leaf modules and starts the recursion from the seed
  // tree's codelength and its leaf modules' terms. The fine-tuned sub modules had no term
  // yet, so the recursion summed to 5.09 bits for a tree of 3.37. Only a dissolve in the
  // prune step re-scored the tree, and here nothing is dissolved.
  const std::string resultPath = "fast_hierarchical_ninetriangles_result.tree";
  double codelength = 0.0;
  {
    InfomapWrapper im(infomap::test::defaultFlags("-F --cluster-data " + infomap::test::clusterFixturePath("ninetriangles_ragged_three_level.tree")));
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    infomap::test::checkRunSanity(im);
    codelength = im.codelength();
    infomap::writeTree(im.result(), resultPath, false);
  }

  InfomapWrapper reader(infomap::test::defaultFlags("--no-infomap --cluster-data " + resultPath));
  reader.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  reader.run();
  infomap::test::checkApproxCodelength(reader.codelength(), codelength, 1e-9);
  infomap::test::checkApproxCodelength(codelength, 3.371875026, 1e-9);

  std::remove(resultPath.c_str());
}

TEST_CASE("Fast hierarchical search from a seeded tree never codes worse than its top modules flat (#1356) [fast][core][partition][tree]")
{
  // Two ways -F kept a seeded sub-tree that codes worse than its module flat, both from
  // the cluster fuzzer. ninetriangles: top module 1 is ragged in the seed, so it was
  // never fine-tuned, and nothing compared its seeded sub-modules with it flat (0.28
  // bits). unbalanced: fine-tuning top module 1 found one sub module and wrapped the
  // leaves in it, the recursion split that, and under --preferred-number-of-modules the
  // dissolve pass that would lift it does not run (0.13 bits).
  const std::string header = "# path flow name node_id\n";
  const std::string unbalanced = "*Edges\n1 2 10\n1 3 10\n2 3 10\n4 5 10\n4 6 10\n5 6 10\n7 8 10\n7 9 10\n8 9 10\n3 4 0.3\n6 7 0.3\n9 1 0.3\n"
                                 "10 11 1\n10 12 1\n10 13 1\n11 12 1\n12 16 1\n13 14 1\n13 15 1\n14 15 1\n15 17 1\n16 17 1\n16 18 1\n17 18 1\n"
                                 "19 20 1\n19 21 1\n19 22 1\n20 21 1\n21 25 1\n22 23 1\n22 24 1\n23 24 1\n24 26 1\n25 26 1\n25 27 1\n26 27 1\n"
                                 "28 29 1\n28 30 1\n28 31 1\n29 30 1\n30 34 1\n31 32 1\n31 33 1\n32 33 1\n33 35 1\n34 35 1\n34 36 1\n35 36 1\n"
                                 "18 19 0.5\n27 28 0.5\n36 10 0.5\n7 10 0.05\n";
  const std::string unbalancedPath = "fast_seeded_unbalanced.net";
  {
    std::ofstream out(unbalancedPath.c_str());
    out << unbalanced;
  }

  struct Case {
    std::string name;
    std::string networkPath;
    std::string seed;
    const char* flags;
  };
  const std::vector<Case> cases = {
    { "ninetriangles", infomap::test::repoPath("examples/networks/ninetriangles.net"), header + "1:1:1 0.1 \"1\" 1\n1:1:2 0.1 \"2\" 2\n1:2:1 0.1 \"3\" 3\n1:2:2 0.1 \"4\" 4\n1:3:1:1 0.1 \"6\" 6\n2:1:1 0.1 \"5\" 5\n2:2:1 0.1 \"7\" 7\n2:2:2 0.1 \"8\" 8\n", "" },
    { "unbalanced", unbalancedPath, header + "1:1:1 0.1 \"1\" 1\n1:1:2 0.1 \"2\" 2\n1:2:1 0.1 \"3\" 3\n1:2:2 0.1 \"4\" 4\n2:1:1 0.1 \"6\" 6\n3:1 0.1 \"7\" 7\n4:1 0.1 \"8\" 8\n", " --preferred-number-of-modules 2" },
  };

  for (const auto& c : cases) {
    CAPTURE(c.name);
    const std::string seedPath = std::string("fast_seeded_") + c.name + ".tree";
    const std::string topPath = std::string("fast_seeded_") + c.name + "_top.clu";
    {
      std::ofstream out(seedPath.c_str());
      out << c.seed;
    }

    double codelength = 0.0;
    {
      InfomapWrapper im(infomap::test::defaultFlags(std::string("-F --cluster-data ") + seedPath + c.flags));
      im.readInputData(c.networkPath);
      im.run();
      infomap::test::checkRunSanity(im);
      codelength = im.codelength();
      std::ofstream out(topPath.c_str());
      out << "# node_id module\n";
      for (const auto& nodeModule : im.getModules(1))
        out << nodeModule.first << ' ' << nodeModule.second << '\n';
    }

    InfomapWrapper top(infomap::test::defaultFlags(std::string("--two-level --no-infomap --cluster-data ") + topPath + c.flags));
    top.readInputData(c.networkPath);
    top.run();
    CHECK(codelength <= top.codelength() + 1e-9 * std::max(1.0, std::abs(codelength)));

    std::remove(seedPath.c_str());
    std::remove(topPath.c_str());
  }
  std::remove(unbalancedPath.c_str());
}

TEST_CASE("Fast hierarchical fine-tuning keeps each module's flow when a sub-search merges its leaf modules (#1347) [fast][core][partition][tree]")
{
  // From the cluster fuzzer. Top module 1 holds the three triangles and node 14, a node
  // from another part of the network. Fine-tuning it merged the triangles into one sub
  // module and split 14 off, but the new sub modules were keyed by the leaves' indices,
  // which still named the three seeded modules, so each got a copy of the merged module's
  // flow: 2.13 under a module of 0.72. Debug builds threw on the flow invariant, and a
  // release build reported 4.22 bits for a tree that codes 3.16.
  const std::string header = "# path flow name node_id\n";
  const std::string unbalanced = "*Edges\n1 2 10\n1 3 10\n2 3 10\n4 5 10\n4 6 10\n5 6 10\n7 8 10\n7 9 10\n8 9 10\n3 4 0.3\n6 7 0.3\n9 1 0.3\n"
                                 "10 11 1\n10 12 1\n10 13 1\n11 12 1\n12 16 1\n13 14 1\n13 15 1\n14 15 1\n15 17 1\n16 17 1\n16 18 1\n17 18 1\n"
                                 "19 20 1\n19 21 1\n19 22 1\n20 21 1\n21 25 1\n22 23 1\n22 24 1\n23 24 1\n24 26 1\n25 26 1\n25 27 1\n26 27 1\n"
                                 "28 29 1\n28 30 1\n28 31 1\n29 30 1\n30 34 1\n31 32 1\n31 33 1\n32 33 1\n33 35 1\n34 35 1\n34 36 1\n35 36 1\n"
                                 "18 19 0.5\n27 28 0.5\n36 10 0.5\n7 10 0.05\n";
  const std::string networkPath = "fast_fine_tune_1347.net";
  const std::string seedPath = "fast_fine_tune_1347.tree";
  const std::string resultPath = "fast_fine_tune_1347_result.tree";
  {
    std::ofstream out(networkPath.c_str());
    out << unbalanced;
  }
  {
    std::ofstream out(seedPath.c_str());
    out << header << "1:1:1 0.1 \"7\" 7\n1:1:2 0.1 \"9\" 9\n1:1:3 0.1 \"8\" 8\n1:2:1 0.1 \"1\" 1\n1:2:2 0.1 \"3\" 3\n1:2:3 0.1 \"2\" 2\n"
        << "1:3:1 0.1 \"4\" 4\n1:3:2 0.1 \"6\" 6\n1:3:3 0.1 \"5\" 5\n1:3:4 0.1 \"14\" 14\n";
  }

  double codelength = 0.0;
  {
    InfomapWrapper im(infomap::test::defaultFlags("-F --cluster-data " + seedPath));
    im.readInputData(networkPath);
    im.run();
    infomap::test::checkRunSanity(im);
    codelength = im.codelength();

    const std::function<void(const infomap::InfoNode&)> checkFlow = [&](const infomap::InfoNode& node) {
      if (node.isLeaf())
        return;
      double childFlow = 0.0;
      for (const auto& child : node) {
        childFlow += child.data.flow;
        checkFlow(child);
      }
      CHECK(childFlow == doctest::Approx(node.data.flow).epsilon(1e-9));
    };
    checkFlow(im.root());
    infomap::writeTree(im.result(), resultPath, false);
  }

  // The tree it returns has the codelength it reports.
  InfomapWrapper reader(infomap::test::defaultFlags("--no-infomap --cluster-data " + resultPath));
  reader.readInputData(networkPath);
  reader.run();
  infomap::test::checkApproxCodelength(reader.codelength(), codelength, 1e-9);

  std::remove(networkPath.c_str());
  std::remove(seedPath.c_str());
  std::remove(resultPath.c_str());
}

TEST_CASE("The non-trivial top-module count describes the tree after the prune (#1361) [fast][core][partition][tree]")
{
  // The prune dissolves one of ninetriangles' three super modules into its three
  // triangles, leaving five top modules of three children each. The count was last
  // taken before the prune and the summary reported 3 non-trivial modules.
  InfomapWrapper im("--seed 1 --silent --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();

  REQUIRE(im.numTopModules() == 5);
  unsigned int numNonTrivial = 0;
  for (const auto& module : im.root()) {
    if (module.childDegree() > 1)
      ++numNonTrivial;
  }
  CHECK(numNonTrivial == 5);
  CHECK(im.numNonTrivialTopModules() == numNonTrivial);
}

TEST_CASE("Fast hierarchical search on a state network reports the codelength of the tree it returns (#1262) [fast][core][partition][tree]")
{
  // -F made the fine-tuned sub modules with the flow data only, not the physical nodes the
  // memory map equation prices a module by, so it priced them as if each state were its own
  // node: 4.498 bits reported for a tree of 3.472.
  // Second-order ninetriangles: state (w->u) sits in physical node u and links to (u->v) for
  // every neighbour v of u, the step back to w with weight 0.2.
  std::vector<std::pair<unsigned int, unsigned int>> edges;
  {
    std::ifstream in(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    std::string line;
    while (std::getline(in, line)) {
      std::istringstream fields(line);
      unsigned int a = 0, b = 0;
      if (!line.empty() && std::isdigit(static_cast<unsigned char>(line[0])) && (fields >> a >> b))
        edges.emplace_back(a, b);
    }
  }
  std::vector<unsigned int> nodeOrder;
  std::map<unsigned int, std::vector<unsigned int>> neighbours;
  for (const auto& edge : edges) {
    for (auto pair : { edge, std::make_pair(edge.second, edge.first) }) {
      if (neighbours.find(pair.first) == neighbours.end())
        nodeOrder.push_back(pair.first);
      neighbours[pair.first].push_back(pair.second);
    }
  }
  std::map<std::pair<unsigned int, unsigned int>, unsigned int> stateId;
  std::vector<std::pair<unsigned int, unsigned int>> states;
  for (auto u : nodeOrder)
    for (auto w : neighbours[u]) {
      states.emplace_back(w, u);
      stateId[{ w, u }] = static_cast<unsigned int>(states.size());
    }
  const auto addInput = [&](InfomapWrapper& im) {
    for (unsigned int i = 0; i < states.size(); ++i)
      im.addStateNode(i + 1, states[i].second);
    for (const auto& state : states)
      for (auto v : neighbours[state.second])
        im.addLink(stateId[state], stateId[{ state.second, v }], v == state.first ? 0.2 : 1.0);
  };

  // The three-level tree a search with -N 5 finds, on physical node ids.
  const std::string seedPath = "fast_hierarchical_states_seed.tree";
  const std::string resultPath = "fast_hierarchical_states_result.tree";
  {
    std::ofstream out(seedPath.c_str());
    const std::vector<std::pair<std::string, unsigned int>> rows = {
      { "1:1:1", 19 }, { "1:1:2", 20 }, { "1:1:3", 21 }, { "1:2:1", 22 }, { "1:2:2", 23 }, { "1:2:3", 24 }, { "1:3:1", 25 }, { "1:3:2", 26 }, { "1:3:3", 27 },
      { "2:1:1", 10 }, { "2:1:2", 11 }, { "2:1:3", 12 }, { "2:2:1", 16 }, { "2:2:2", 17 }, { "2:2:3", 18 }, { "2:3:1", 13 }, { "2:3:2", 14 }, { "2:3:3", 15 },
      { "3:1", 4 }, { "3:2", 5 }, { "3:3", 6 }, { "4:1", 7 }, { "4:2", 8 }, { "4:3", 9 }, { "5:1", 1 }, { "5:2", 2 }, { "5:3", 3 }
    };
    for (const auto& row : rows)
      out << row.first << " 0 \"" << row.second << "\" " << row.second << "\n";
  }

  double codelength = 0.0;
  {
    InfomapWrapper im(infomap::test::defaultFlags("--directed -F --cluster-data " + seedPath));
    addInput(im);
    im.run();
    infomap::test::checkRunSanity(im);
    codelength = im.codelength();
    infomap::writeTree(im.result(), resultPath, true);
  }

  InfomapWrapper reader(infomap::test::defaultFlags("--directed --no-infomap --cluster-data " + resultPath));
  addInput(reader);
  reader.run();
  infomap::test::checkApproxCodelength(reader.codelength(), codelength, 1e-9);
  CHECK(codelength == doctest::Approx(3.4716).epsilon(1e-4)); // was 4.49806

  std::remove(seedPath.c_str());
  std::remove(resultPath.c_str());
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
TEST_CASE("Regularized multilayer one-module fallback reports the codelength of its tree (#1285) [fast][core][partition][tree][regularized]")
{
  // The regularized multilayer objective gives one module holding every node exit flow,
  // while the one-level codelength prices the root with none. The fallback compared the
  // search with the one-level codelength and reported it: 2.284 bits for a one-module
  // tree that reads back as 2.699, and the search had found 2.667 with two modules.
  // Since #1101 gave each layer its own node count, both searches end at one module
  // themselves, and since the leaf flow leaves out the inter-layer self-links (#1287), that
  // module has no exit flow and costs the one-level codelength. What is left is the round trip.
  struct Case {
    std::string flags;
    unsigned int numTopModules;
    double codelength;
  };
  const std::vector<Case> cases = {
    { "--regularized", 1, 2.296430569 }, // 2.671639472 before #1287
    { "--regularized --directed", 1, 2.297836545 }, // 2.851861954 before #1287
  };
  const std::string resultPath = "regularized_multilayer_one_module_result.tree";
  for (const auto& c : cases) {
    CAPTURE(c.flags);
    double codelength = 0.0;
    {
      InfomapWrapper im(infomap::test::defaultFlags(c.flags));
      im.readInputData(infomap::test::repoPath("examples/networks/multilayer_intra.net"));
      im.run();
      codelength = im.codelength();
      CHECK(im.numTopModules() == c.numTopModules);
      infomap::writeTree(im.result(), resultPath, true);
    }

    InfomapWrapper reader(infomap::test::defaultFlags(c.flags + " --no-infomap --cluster-data " + resultPath));
    reader.readInputData(infomap::test::repoPath("examples/networks/multilayer_intra.net"));
    reader.run();
    infomap::test::checkApproxCodelength(reader.codelength(), codelength, 1e-9);
    infomap::test::checkApproxCodelength(codelength, c.codelength, 1e-9);
  }
  std::remove(resultPath.c_str());
}
#endif

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
TEST_CASE("Columnar regularized multilayer codes the per-layer teleport prior as OO does (#828) [fast][core][partition][regularized][columnar-contract]")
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

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
TEST_CASE("Regularized multilayer: a module holding every node has no exit flow (#1287) [fast][core][partition][regularized]")
{
  // The flow calculator's leaf enter and exit flow counted the inter-layer self-links,
  // which the tree drops, so a module holding every node kept their flow as exit flow:
  // 0.0810 on multilayer_intra.net, which priced one module at 2.699 bits against the
  // one-level 2.284. At Markov time 2 the leaf flow was the walk's at t = 1 while the
  // links were scaled, and the module got enter flow -0.733, refused by the guard.
  for (const std::string flags : { "--regularized", "--regularized --directed", "--regularized --markov-time 2", "--regularized --directed --markov-time 2" }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags(flags + " --no-infomap"));
    im.readInputData(infomap::test::repoPath("examples/networks/multilayer_intra.net"));
    std::map<unsigned int, unsigned int> partition;
    for (unsigned int stateId = 0; stateId < 10; ++stateId)
      partition[stateId] = 1;
    infomap::test::setInitialPartition(im, partition);
    im.run();
    REQUIRE(im.numTopModules() == 1);
    const auto& module = *im.root().firstChild();
    CHECK(module.childDegree() == 10);
    CHECK(std::abs(module.data.exitFlow) < 1e-12);
    CHECK(std::abs(module.data.enterFlow) < 1e-12);
    infomap::test::checkApproxCodelength(im.codelength(), im.getOneLevelCodelength(), 1e-9);
  }
}

TEST_CASE("Regularized multilayer: a tree deeper than two levels keeps its modules' per-layer teleportation (#1022) [fast][core][partition][tree][regularized]")
{
  // A tree deeper than two levels is read by adding up module flow from the leaves, and that
  // left out the teleportation within each layer, which the optimizer prices. Wrapping the
  // modules of a two-level tree in one super module adds a level that costs nothing: the
  // root's codebook is empty, and the super module's codebook is the old index codebook. On
  // multilayer_intra.net the wrapped tree read back at 2.128 bits against 2.929 (2.384
  // against 3.143 with --directed), and a restored winner deeper than two levels wrote a
  // codelength below the one the search reported for it.
  const std::vector<std::vector<unsigned int>> modules = { { 0, 1, 2 }, { 3, 5, 7 }, { 4, 6, 8, 9 } };
  // State id -> (physical id, layer id) as the parser numbers them
  const std::map<unsigned int, std::pair<unsigned int, unsigned int>> nodeOfState = {
    { 0, { 1, 1 } }, { 1, { 4, 1 } }, { 2, { 5, 1 } }, { 3, { 1, 2 } }, { 4, { 2, 1 } },
    { 5, { 2, 2 } }, { 6, { 3, 1 } }, { 7, { 3, 2 } }, { 8, { 4, 2 } }, { 9, { 5, 2 } }
  };
  const std::string twoLevelTree = "regularized_multilayer_two_level.tree";
  const std::string wrappedTree = "regularized_multilayer_wrapped.tree";
  const std::vector<std::pair<std::string, std::string>> treeFiles { { twoLevelTree, "" }, { wrappedTree, "1:" } };
  for (const auto& treeFile : treeFiles) {
    const std::string& prefix = treeFile.second;
    std::ofstream out(treeFile.first);
    out << "# state level\n";
    for (unsigned int module = 0; module < modules.size(); ++module) {
      for (unsigned int child = 0; child < modules[module].size(); ++child) {
        const unsigned int stateId = modules[module][child];
        const auto& ids = nodeOfState.at(stateId);
        out << prefix << module + 1 << ":" << child + 1 << " 0 \"" << stateId << "\" " << stateId << " " << ids.first << " " << ids.second << "\n";
      }
    }
  }

  for (const std::string flags : { "--regularized", "--regularized --directed" }) {
    CAPTURE(flags);
    const auto codelengthOf = [&flags](const std::string& tree, unsigned int numLevels) {
      InfomapWrapper im(infomap::test::defaultFlags(flags + " --no-infomap --cluster-data " + tree));
      im.readInputData(infomap::test::repoPath("examples/networks/multilayer_intra.net"));
      im.run();
      CHECK(im.maxTreeDepth() == numLevels);
      return im.codelength();
    };
    infomap::test::checkApproxCodelength(codelengthOf(wrappedTree, 3), codelengthOf(twoLevelTree, 2), 1e-12);
  }
  std::remove(twoLevelTree.c_str());
  std::remove(wrappedTree.c_str());
}
#endif

TEST_CASE("An unknown node id in cluster data leaves the partition alone [fast][core][partition][parser]")
{
  // std::map::operator[] inserted the unknown id with a default index of 0, so it
  // reassigned the *first* leaf node to the stray module and marked it as covered,
  // which also silenced the note about nodes genuinely missing an assignment (#898).
  // Compared as a grouping rather than as raw module indices, which get renumbered:
  // nodes are visited in state-id order and each new parent gets the next group number,
  // so two runs agree exactly when they put the same nodes together.
  auto groupingFrom = [](const std::string& clusterFile) {
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap"));
    im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
    im.m_search.initNetwork(im.network());
    initPartitionFromFile(im, infomap::test::clusterFixturePath(clusterFile), false);

    std::map<unsigned int, const infomap::InfoNode*> parentByStateId;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      const auto& node = *it;
      parentByStateId[node.stateId] = node.parent();
    }

    std::map<const infomap::InfoNode*, unsigned int> groupOfParent;
    std::map<unsigned int, unsigned int> grouping;
    for (const auto& it : parentByStateId) {
      const auto inserted = groupOfParent.emplace(it.second, static_cast<unsigned int>(groupOfParent.size()));
      grouping[it.first] = inserted.first->second;
    }
    return grouping;
  };

  const auto clean = groupingFrom("twotriangles_two_modules.clu");
  const auto withUnknownId = groupingFrom("twotriangles_two_modules_unknown_id.clu");

  REQUIRE(clean.size() == 6);
  // Two groups of three, and the first leaf is not pulled out into the stray module.
  CHECK(clean.at(1) == clean.at(2));
  CHECK(clean.at(1) == clean.at(3));
  CHECK(clean.at(1) != clean.at(4));
  CHECK(withUnknownId == clean);
}

TEST_CASE("Tree cluster-data reinit and rerun stay stable on the same instance [fast][core][partition][lifecycle][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  auto runTreePartition = [&]() {
    im.m_search.initNetwork(im.network());
    initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_three_level.tree"), false);

    CHECK(im.numLeafNodes() == 6);
    CHECK(im.numTopModules() == 2);
    CHECK(im.numLevels() == 3);

    const auto modules = im.getMultilevelModules(false);
    CHECK(modules.size() == 6);
    CHECK(modules.at(1).size() == 2);
    CHECK(modules.at(2).size() == 2);
    CHECK(modules.at(3).size() == 2);
    CHECK(modules.at(4).size() == 2);
    CHECK(modules.at(5).size() == 2);
    CHECK(modules.at(6).size() == 2);

    im.run();
    infomap::test::checkRunSanity(im);
  };

  runTreePartition();
  const auto firstModules = im.getMultilevelModules(false);
  const auto firstCodelength = im.codelength();
  const auto firstIndexCodelength = im.getIndexCodelength();
  const auto firstNumLevels = im.numLevels();

  runTreePartition();

  CHECK(im.getMultilevelModules(false) == firstModules);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  CHECK(im.getIndexCodelength() == doctest::Approx(firstIndexCodelength));
  CHECK(im.numLevels() == firstNumLevels);
}

TEST_CASE("A two-level partition re-initialised after a multi-level one scores the leaves [fast][core][partition][lifecycle]")
{
  // #831: the objective's network-level terms (the base map equation's
  // nodeFlow_log_nodeFlow) describe whichever network was active when they were last
  // initialised. The multi-level branch of initTree leaves them initialised for the
  // *module* network, and the two-level route did not restore them, so re-initialising a
  // two-level partition on the same instance scored the leaves against the module
  // network's terms -- off by one whole one-level codelength. On politicalblogs that came
  // out negative and was written to the .tree file while the console reported the correct
  // value. Pinned as: the same partition must score the same on a reused instance as on a
  // fresh one.
  auto twoLevelCodelength = [](InfomapWrapper& im) {
    initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_two_modules.clu"), false);
    return im.codelength();
  };
  // --no-infomap so the flow is calculated (the codelength is 0 without it) while no
  // search runs, keeping each instance's only module state the one this test gives it.
  auto makeInstance = [] {
    return infomap::test::makeRunningInfomap(
        [](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net")); },
        "--no-infomap");
  };

  auto fresh = makeInstance();
  const auto expected = twoLevelCodelength(*fresh);
  REQUIRE(expected > 0.0);

  auto reused = makeInstance();
  // A multi-level partition first -- this is what left the terms behind.
  initPartitionFromFile(*reused, infomap::test::clusterFixturePath("twotriangles_three_level.tree"), false);
  REQUIRE(reused->numLevels() == 3);

  CHECK(twoLevelCodelength(*reused) == doctest::Approx(expected));
  CHECK(reused->getIndexCodelength() == doctest::Approx(fresh->getIndexCodelength()));
}

TEST_CASE("A flat tree materialization scores its modules [fast][core][partition][lifecycle]")
{
  // #1002: initTree's `maxDepth == 2 || twoLevel` shortcut returned straight out of
  // initPartition, which updates the objective's aggregate bookkeeping but writes no
  // InfoNode::codelength. Only the deep branch scored the tree, so a flat materialization
  // left every module holding whatever it held before. Here that is 0 on a fresh
  // instance; on a reused one it is a stale value from an earlier, deeper partition.
  // --no-infomap keeps the search out of it: with a search running, partition() rescores
  // the tree at the end and the gap is invisible.
  auto im = infomap::test::makeRunningInfomap(
      [](InfomapWrapper& wrapper) { wrapper.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net")); },
      "--no-infomap --two-level");

  // A three-level tree under --two-level takes the shortcut through its second
  // predicate, keeping only each leaf's top-level module.
  initPartitionFromFile(*im, infomap::test::clusterFixturePath("twotriangles_three_level.tree"), false);
  REQUIRE(im->numLevels() == 2);
  REQUIRE(im->codelength() > 0.0);

  // Root plus the two modules; the leaves have no codelength of their own.
  CHECK(numScoredModules(im->root()) == 3);
  CHECK(sumModuleCodelengths(im->root()) == doctest::Approx(im->codelength()));
}

TEST_CASE("A restored flat best-of-N winner keeps its module codelengths [fast][core][partition][lifecycle]")
{
  // #1002, as users met it: restoreBestTrial re-materializes the winning tree through
  // initTree and immediately rewrites the output file, so when the winner was flat every
  // modules[].codelength in the JSON output came out 0 -- while the same run at
  // --num-trials 1 wrote real values, because nothing restored. ninetriangles under
  // --two-level reaches the same codelength in every trial, so trial 1 stays the best and
  // the restore always fires.
  InfomapWrapper im("--seed 123 --num-trials 10 --silent --two-level --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();

  REQUIRE(im.numLevels() == 2);
  // Root plus seven module nodes: six triangles and one module of three triangles.
  CHECK(numScoredModules(im.root()) == 8);
  CHECK(sumModuleCodelengths(im.root()) == doctest::Approx(im.codelength()));
}

TEST_CASE("A restored best-of-N winner keeps the tree order of its trial [fast][core][partition][lifecycle]")
{
  // #1202: restoreBestTrial rebuilds a two-level winner through initPartition, which
  // creates the modules in node id order, so module 1 was the triangle on the lowest
  // ids and not the clique with the most flow. Every trial starts from that partition,
  // the optimum, so the trials tie, trial 1 is restored, and the tree must be the
  // one-trial tree. A search from scratch can end in one module with some standard
  // libraries.
  const std::string clu = "restored_order.clu";
  {
    std::ofstream out(clu);
    out << "# node_id module\n1 1\n2 1\n3 1\n4 2\n5 2\n6 2\n7 2\n8 2\n9 2\n";
  }

  using Leaves = std::vector<std::pair<unsigned int, std::vector<unsigned int>>>;
  const auto run = [&clu](const std::string& flags, bool hard) {
    InfomapWrapper im("--seed 1 --silent --two-level --no-file-output --cluster-data " + clu + " " + flags);
    im.getConfig().clusterDataIsHard = hard;
    im.addLink(1, 2);
    im.addLink(2, 3);
    im.addLink(3, 1);
    im.addLink(3, 4);
    for (unsigned int a = 4; a < 10; ++a)
      for (unsigned int b = a + 1; b < 10; ++b)
        im.addLink(a, b);
    im.run();
    double lastFlow = 1.0;
    for (const auto& module : im.root()) {
      CHECK(module.data.flow <= lastFlow);
      lastFlow = module.data.flow;
    }
    Leaves leaves;
    for (auto it(im.iterLeafNodes()); !it.isEnd(); ++it) {
      const auto& path = it.path();
      leaves.emplace_back(it->stateId, std::vector<unsigned int>(path.begin(), path.end()));
    }
    return leaves;
  };

  for (const bool hard : { false, true }) {
    CAPTURE(hard);
    const auto oneTrial = run("--num-trials 1", hard);
    CHECK(oneTrial.front().first == 4); // the clique is module 1
    CHECK(oneTrial.back().second.front() == 2);
    CHECK(run("--num-trials 2", hard) == oneTrial);
    CHECK(run("--num-trials 2 --parallel-trials", hard) == oneTrial);
  }

  std::remove(clu.c_str());
}

TEST_CASE("The search keeps the modules of a large network in step with its nodes [fast][core][partition]")
{
  // A ring of cliques with over a thousand nodes, and with over a thousand modules after
  // the first pass, so that both levels keep the modules of their nodes in a dense array.
  constexpr unsigned int numCliques = 1200;
  constexpr unsigned int cliqueSize = 4;
  const auto build = [](InfomapWrapper& im) {
    for (unsigned int c = 0; c < numCliques; ++c) {
      const unsigned int first = c * cliqueSize;
      for (unsigned int a = 0; a < cliqueSize; ++a)
        for (unsigned int b = a + 1; b < cliqueSize; ++b)
          im.addLink(first + a, first + b);
      im.addLink(first, (first + cliqueSize + 1) % (numCliques * cliqueSize));
    }
  };

  for (const std::string flags : { "", "--directed" }) {
    CAPTURE(flags);
    InfomapWrapper im("--seed 1 --silent --two-level --no-file-output " + flags);
    build(im);
    im.run();

    const auto modules = im.getModules();
    REQUIRE(modules.size() == numCliques * cliqueSize);
    unsigned int numSplitCliques = 0;
    for (unsigned int c = 0; c < numCliques; ++c) {
      for (unsigned int a = 1; a < cliqueSize; ++a) {
        if (modules.at(c * cliqueSize + a) != modules.at(c * cliqueSize)) {
          ++numSplitCliques;
          break;
        }
      }
    }
    CHECK(numSplitCliques == 0);

    // The codelength that the search added up move by move is that of its partition
    InfomapWrapper scored("--silent --two-level --no-infomap --no-file-output " + flags);
    build(scored);
    std::vector<unsigned int> nodeIds, moduleIds;
    for (const auto& nodeModule : modules) {
      nodeIds.push_back(nodeModule.first);
      moduleIds.push_back(nodeModule.second);
    }
    scored.setInitialPartition(nodeIds, moduleIds);
    scored.run();
    CHECK(scored.codelength() == doctest::Approx(im.codelength()).epsilon(1e-10));
  }
}

TEST_CASE("Pretty per-level codelength renders a structured levels table [fast][core][partition][output]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--directed -0 --no-file-output --pretty"));
  im.readInputData(infomap::test::repoPath("examples/networks/modular_wd.net"));
  im.run();

  std::ostringstream output;
  const auto levels = infomap::perLevelCodelength(im.root());
  infomap::printPerLevelCodelength(levels, output);
  const auto numLevels = levels.size();
  const auto text = output.str();

  CHECK(numLevels >= 2);
  CHECK(text.find("Levels") != std::string::npos);
  CHECK(text.find("Level  Modules  Leaves  Avg children  Module bits  Leaf bits  Total bits") != std::string::npos);
  CHECK(text.find("Total") != std::string::npos);
  CHECK(text.find("Per level number of modules") == std::string::npos);
  CHECK(text.find("2.700302") != std::string::npos);
}

TEST_CASE("Per-level aggregation survives a module with both kinds of child [fast][core][partition][output]")
{
  // Cluster data can no longer deliver this shape -- it is rejected at intake -- but the
  // aggregation is a shared reporting path and used to read only the first child to
  // decide whether a module holds leaves. A leaf sibling *after* a sub-module was then
  // recursed into and its null firstChild dereferenced (SIGSEGV), while a leaf *before*
  // one returned early and dropped every remaining sub-module from the table. Built by
  // hand so the guarantee is pinned even though no input can reach it (#898).
  InfoNode root;
  auto* module = new InfoNode({}, 100);
  auto* leafBeside = new InfoNode({}, 1);
  auto* subModule = new InfoNode({}, 200);
  auto* nestedLeafA = new InfoNode({}, 2);
  auto* nestedLeafB = new InfoNode({}, 3);

  root.addChild(NodePtr(module));
  // Sub-module first, then the leaf: the order that used to crash.
  module->addChild(NodePtr(subModule));
  module->addChild(NodePtr(leafBeside));
  subModule->addChild(NodePtr(nestedLeafA));
  subModule->addChild(NodePtr(nestedLeafB));

  std::vector<infomap::PerLevelStat> levels;
  CHECK_NOTHROW(levels = infomap::perLevelCodelength(root));

  // Three levels of nodes, and every leaf accounted for: one beside the sub-module and
  // two inside it.
  CHECK(levels.size() == 3);
  unsigned int totalLeaves = 0;
  for (const auto& level : levels)
    totalLeaves += level.numLeafNodes;
  CHECK(totalLeaves == 3);
}

TEST_CASE("InfoNode hierarchy mutations preserve parentage and child order [fast][core][partition][tree]")
{
  InfoNode root;

  auto* childA = new InfoNode({}, 10);
  auto* childB = new InfoNode({}, 20);
  auto* childC = new InfoNode({}, 30);
  root.addChild(NodePtr(childA));
  root.addChild(NodePtr(childB));
  root.addChild(NodePtr(childC));

  CHECK(root.childDegree() == 3);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 20, 30 });

  CHECK(root.collapseChildren() == 3);
  CHECK(root.childDegree() == 0);
  CHECK(root.firstChild() == nullptr);
  CHECK(root.lastChild() == nullptr);

  CHECK(root.expandChildren() == 3);
  CHECK(root.childDegree() == 3);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 20, 30 });
  CHECK(childA->parent() == &root);
  CHECK(childB->parent() == &root);
  CHECK(childC->parent() == &root);

  const auto children = root.takeChildren();
  CHECK(children.size() == 3);
  CHECK(root.childDegree() == 0);
  CHECK(root.firstChild() == nullptr);
  CHECK(root.lastChild() == nullptr);

  auto* rebuiltA = new InfoNode({}, 40);
  auto* rebuiltB = new InfoNode({}, 50);
  root.addChild(NodePtr(rebuiltA));
  root.addChild(NodePtr(rebuiltB));

  CHECK(root.childDegree() == 2);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 40, 50 });
}

// With an engine of the host, coarse-tuning searches every module again. The standard engine
// draws the same numbers as the built-in one, so the two runs have to agree.
TEST_CASE("Coarse-tuning finds the same when it reuses the sub-modules of unchanged modules [fast][core][partition][tree]")
{
  const auto run = [](const std::string& flags, bool withHostEngine) {
    InfomapWrapper im(infomap::test::defaultFlags(flags));
    if (withHostEngine)
      im.setRandomEngine(std::mt19937());
    // A ring where most links are short, so that tuning keeps moving borders between modules
    std::mt19937 links(7);
    for (unsigned int node = 0; node < 1000; ++node) {
      for (unsigned int k = 0; k < 3; ++k) {
        im.addLink(node, (node + 1 + links() % 12) % 1000);
      }
      if (node % 10 == 0)
        im.addLink(node, links() % 1000);
    }
    im.run();
    std::vector<unsigned int> modules;
    for (auto* leaf : im.leafNodes())
      modules.push_back(leaf->parent()->childIndex());
    return std::make_pair(im.codelength(), modules);
  };

  for (const char* flags : { "--two-level", "--directed --two-level --num-trials 3", "" }) {
    CAPTURE(flags);
    CHECK(run(flags, false) == run(flags, true));
  }
}

TEST_CASE("Reinitializing a network clears collapsed root children [fast][core][partition][tree]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  CHECK(im.root().childDegree() == 6);
  CHECK(im.root().collapseChildren() == 6);
  CHECK(im.root().childDegree() == 0);

  im.m_search.initNetwork(im.network());

  CHECK(im.root().childDegree() == 6);
  CHECK(im.root().collapsedFirstChild() == nullptr);
  CHECK(im.root().collapsedLastChild() == nullptr);
}

TEST_CASE("InfoNode deleteChildren also clears collapsed children [fast][core][partition][tree]")
{
  InfoNode root;
  root.addChild(NodePtr(new InfoNode({}, 10)));
  root.addChild(NodePtr(new InfoNode({}, 20)));

  CHECK(root.collapseChildren() == 2);
  CHECK(root.childDegree() == 0);
  CHECK(root.firstChild() == nullptr);
  CHECK(root.collapsedFirstChild() != nullptr);

  root.deleteChildren();

  CHECK(root.childDegree() == 0);
  CHECK(root.firstChild() == nullptr);
  CHECK(root.lastChild() == nullptr);
  CHECK(root.collapsedFirstChild() == nullptr);
  CHECK(root.collapsedLastChild() == nullptr);
}

TEST_CASE("InfoNode deleteChildren clears both active and collapsed child chains [fast][core][partition][tree][ownership]")
{
  InfoNode root;
  root.addChild(NodePtr(new InfoNode({}, 10)));
  root.addChild(NodePtr(new InfoNode({}, 20)));

  CHECK(root.collapseChildren() == 2);
  root.addChild(NodePtr(new InfoNode({}, 30)));

  root.deleteChildren();

  CHECK(root.childDegree() == 0);
  CHECK(root.firstChild() == nullptr);
  CHECK(root.lastChild() == nullptr);
  CHECK(root.collapsedFirstChild() == nullptr);
  CHECK(root.collapsedLastChild() == nullptr);
}

TEST_CASE("A copy of an InfoNode keeps the meta data [fast][core][partition][tree][ownership]")
{
  InfoNode module;
  module.ensureExtras().metaData = { 3 };

  InfoNode copy(module);
  CHECK(copy.getMetaData() == 3);

  CHECK(module.getMetaData() == 3);
}

TEST_CASE("A copy of an InfoNode is not in the tree [fast][core][partition][tree][ownership]")
{
  InfoNode root;
  auto* before = new InfoNode({}, 1);
  auto* module = new InfoNode({}, 2);
  auto* after = new InfoNode({}, 3);
  for (InfoNode* child : { before, module, after })
    root.addChild(NodePtr(child));
  module->addChild(NodePtr(new InfoNode({}, 4)));

  {
    const InfoNode copy(*module);
    CHECK(copy.stateId == 2);
    CHECK(copy.parent() == &root);
    CHECK(copy.previous() == nullptr);
    CHECK(copy.next() == nullptr);
    CHECK(copy.isLeaf());
    CHECK(copy.childDegree() == 0);
  }

  // Destroying the copy leaves the tree as it was
  CHECK(root.childDegree() == 3);
  CHECK(before->next() == module);
  CHECK(after->previous() == module);
  CHECK(module->childDegree() == 1);
  CHECK(module->firstChild()->parent() == module);
}

TEST_CASE("A copy of an InfoNode does not have the collapsed children [fast][core][partition][tree]")
{
  InfoNode source;
  source.addChild(NodePtr(new InfoNode({}, 10)));
  source.addChild(NodePtr(new InfoNode({}, 20)));

  CHECK(source.collapseChildren() == 2);
  CHECK(source.childDegree() == 0);
  CHECK(source.collapsedFirstChild() != nullptr);
  CHECK(source.collapsedLastChild() != nullptr);

  InfoNode clone(source);

  CHECK(clone.childDegree() == 0);
  CHECK(clone.firstChild() == nullptr);
  CHECK(clone.lastChild() == nullptr);
  CHECK(clone.collapsedFirstChild() == nullptr);
  CHECK(clone.collapsedLastChild() == nullptr);

  source.deleteChildren();
}

TEST_CASE("InfoNode replace mutations preserve flattened tree structure [fast][core][partition][tree]")
{
  InfoNode root;
  auto* moduleA = new InfoNode({}, 100);
  auto* moduleB = new InfoNode({}, 200);
  root.addChild(NodePtr(moduleA));
  root.addChild(NodePtr(moduleB));
  moduleA->addChild(NodePtr(new InfoNode({}, 1)));
  moduleA->addChild(NodePtr(new InfoNode({}, 2)));
  moduleB->addChild(NodePtr(new InfoNode({}, 3)));
  moduleB->addChild(NodePtr(new InfoNode({}, 4)));

  CHECK(root.childDegree() == 2);
  CHECK(moduleA->childDegree() == 2);
  CHECK(moduleB->childDegree() == 2);

  CHECK(moduleA->replaceWithChildren() == 1);
  CHECK(root.childDegree() == 3);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 1, 2, 200 });
  CHECK(root.firstChild()->parent() == &root);
  CHECK(root.firstChild()->next()->parent() == &root);
  CHECK(root.lastChild() == moduleB);

  CHECK(root.replaceChildrenWithGrandChildren() == 1);
  CHECK(root.childDegree() == 4);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 1, 2, 3, 4 });
  for (const auto& child : root) {
    CHECK(child.parent() == &root);
    CHECK(child.isLeaf());
  }
}

TEST_CASE("InfoNode replaceWithChildren reparents a middle child chain before deleting the module [fast][core][partition][tree][ownership]")
{
  InfoNode root;
  auto* before = new InfoNode({}, 10);
  auto* module = new InfoNode({}, 20);
  auto* after = new InfoNode({}, 30);
  root.addChild(NodePtr(before));
  root.addChild(NodePtr(module));
  root.addChild(NodePtr(after));
  module->addChild(NodePtr(new InfoNode({}, 1)));
  module->addChild(NodePtr(new InfoNode({}, 2)));

  CHECK(module->replaceWithChildren() == 1);

  CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 1, 2, 30 });
  CHECK(root.firstChild() == before);
  CHECK(root.lastChild() == after);
  CHECK(before->next()->stateId == 1);
  CHECK(before->next()->parent() == &root);
  CHECK(before->next()->next()->stateId == 2);
  CHECK(before->next()->next()->parent() == &root);
  CHECK(before->next()->next()->next() == after);
  CHECK(after->previous()->stateId == 2);
}

TEST_CASE("ModuleSnapshot finds the modules that hold just the same nodes [fast][core][partition]")
{
  using infomap::ModuleSnapshot;
  constexpr unsigned int none = std::numeric_limits<unsigned int>::max();
  using Modules = std::vector<unsigned int>;

  ModuleSnapshot snapshot;
  CHECK(snapshot.empty());
  CHECK(snapshot.findSameModules({ 0, 0, 1 }) == Modules { none, none, none });

  snapshot.store({ 0, 0, 1, 1, 1, 2 });
  CHECK_FALSE(snapshot.empty());

  // Same nodes under other indices
  CHECK(snapshot.findSameModules({ 5, 5, 0, 0, 0, 3 }) == Modules { 1, none, none, 2, none, 0 });
  // One node left its module for another: neither is the same
  CHECK(snapshot.findSameModules({ 0, 0, 1, 1, 2, 2 }) == Modules { 0, none, none, none, none, none });
  // Merged and split modules
  CHECK(snapshot.findSameModules({ 0, 0, 0, 0, 0, 1 }) == Modules { none, 2, none, none, none, none });
  CHECK(snapshot.findSameModules({ 0, 1, 2, 2, 2, 3 }) == Modules { none, none, 1, 2, none, none });

  snapshot.clear();
  CHECK(snapshot.empty());
}

TEST_CASE("InfoNode liftChildrenIntoParent is exactly reversible and commits like replaceWithChildren [fast][core][partition][tree][ownership]")
{
  InfoNode root;
  auto* before = new InfoNode({}, 10);
  auto* module = new InfoNode({}, 20);
  auto* after = new InfoNode({}, 30);
  root.addChild(NodePtr(before));
  root.addChild(NodePtr(module));
  root.addChild(NodePtr(after));
  auto* first = new InfoNode({}, 1);
  auto* second = new InfoNode({}, 2);
  module->addChild(NodePtr(first));
  module->addChild(NodePtr(second));

  infomap::LiftedModule lifted = module->liftChildrenIntoParent();
  CHECK(root.childDegree() == 4);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 1, 2, 30 });
  CHECK(first->parent() == &root);
  CHECK(second->parent() == &root);
  CHECK(before->next() == first);
  CHECK(after->previous() == second);
  // The module has let go of the children, and knows where it was
  CHECK(module->parent() == &root);
  CHECK(module->isLeaf());

  lifted.restore();
  CHECK(root.childDegree() == 3);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 20, 30 });
  CHECK(module->childDegree() == 2);
  CHECK(first->parent() == module);
  CHECK(second->parent() == module);
  CHECK(first->previous() == nullptr);
  CHECK(second->next() == nullptr);
  CHECK(before->next() == module);
  CHECK(after->previous() == module);
  CHECK(root.firstChild() == before);
  CHECK(root.lastChild() == after);

  // Lift and commit: the same end state replaceWithChildren() produces.
  module->liftChildrenIntoParent(); // and drop the module
  CHECK(root.childDegree() == 4);
  CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 1, 2, 30 });
  CHECK(first->parent() == &root);
  CHECK(second->next() == after);
}

TEST_CASE("InfoNode takes over the children of other modules in order and is renewed around them [fast][core][partition][tree][ownership]")
{
  InfoNode root;
  auto makeModule = [](unsigned int stateId, std::vector<unsigned int> children) {
    auto* module = new InfoNode({}, stateId);
    for (auto child : children)
      module->addChild(NodePtr(new InfoNode({}, child)));
    return module;
  };
  auto* before = makeModule(10, { 1, 2 });
  auto* kept = makeModule(20, { 3, 4, 5 });
  auto* after = makeModule(30, { 6 });
  auto* neighbour = makeModule(40, { 7 });
  root.addChild(NodePtr(kept));
  root.addChild(NodePtr(neighbour));
  kept->addOutEdge(*neighbour, 0.5);
  kept->codelength = 2.0;
  kept->physicalNodes.emplace_back(1, 0.1);
  kept->ensureExtras().stateNodes.push_back(3);

  kept->appendChildrenOf(*after);
  kept->prependChildrenOf(*before);

  CHECK(before->childDegree() == 0);
  CHECK(after->childDegree() == 0);
  CHECK(kept->childDegree() == 6);
  CHECK(childStateIds(*kept) == std::vector<unsigned int> { 1, 2, 3, 4, 5, 6 });
  CHECK(kept->lastChild()->stateId == 6);
  unsigned int numBackwards = 0;
  for (InfoNode* child = kept->lastChild(); child != nullptr; child = child->previous()) {
    CHECK(child->parent() == kept);
    ++numBackwards;
  }
  CHECK(numBackwards == 6);

  delete before;
  delete after;
  neighbour->renew(infomap::FlowData(0.25));
  kept->renew(infomap::FlowData(0.75));

  CHECK(kept->data.flow == doctest::Approx(0.75));
  CHECK(kept->stateId == 0);
  CHECK(kept->codelength == 0.0);
  CHECK(kept->outDegree() == 0);
  CHECK(neighbour->inDegree() == 0);
  CHECK(kept->physicalNodes.empty());
  CHECK(kept->stateNodes().empty());
  CHECK(childStateIds(*kept) == std::vector<unsigned int> { 1, 2, 3, 4, 5, 6 });
  CHECK(kept->parent() == &root);
  CHECK(kept->next() == neighbour);
}

TEST_CASE("InfoNode liftChildrenIntoParent handles first, last and only children [fast][core][partition][tree][ownership]")
{
  {
    InfoNode root;
    auto* module = new InfoNode({}, 20);
    auto* after = new InfoNode({}, 30);
    root.addChild(NodePtr(module));
    root.addChild(NodePtr(after));
    module->addChild(NodePtr(new InfoNode({}, 1)));

    infomap::LiftedModule lifted = module->liftChildrenIntoParent();
    CHECK(childStateIds(root) == std::vector<unsigned int> { 1, 30 });
    CHECK(root.firstChild()->stateId == 1);
    lifted.restore();
    CHECK(childStateIds(root) == std::vector<unsigned int> { 20, 30 });
    CHECK(root.firstChild() == module);
  }
  {
    InfoNode root;
    auto* before = new InfoNode({}, 10);
    auto* module = new InfoNode({}, 20);
    root.addChild(NodePtr(before));
    root.addChild(NodePtr(module));
    module->addChild(NodePtr(new InfoNode({}, 1)));
    module->addChild(NodePtr(new InfoNode({}, 2)));

    infomap::LiftedModule lifted = module->liftChildrenIntoParent();
    CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 1, 2 });
    CHECK(root.lastChild()->stateId == 2);
    lifted.restore();
    CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 20 });
    CHECK(root.lastChild() == module);
  }
  {
    // An only child: the parent becomes a leaf module.
    InfoNode root;
    auto* module = new InfoNode({}, 20);
    root.addChild(NodePtr(module));
    module->addChild(NodePtr(new InfoNode({}, 1)));
    module->addChild(NodePtr(new InfoNode({}, 2)));

    infomap::LiftedModule lifted = module->liftChildrenIntoParent();
    CHECK(root.childDegree() == 2);
    CHECK(root.isLeafModule());
    lifted.restore();
    CHECK(root.childDegree() == 1);
    CHECK(root.firstChild() == module);
    CHECK(root.lastChild() == module);
    CHECK(module->childDegree() == 2);
  }
}

TEST_CASE("Hierarchical search dissolves a super module that no longer pays for its codebook [fast][core][partition][tree]")
{
  // ninetriangles: nine triangles in three groups of three. The super level as a whole
  // saves 0.13 bits over nine top modules, so the level-wide test keeps it -- yet each
  // of the three identical super modules gains 0.014 bits when dissolved alone, and only
  // one may go, because after the first the other two stop paying. A symmetric network
  // whose optimum is a ragged tree; neither level test could see it (#1074).
  std::ostringstream captured;
  InfomapWrapper im("--seed 123 --num-trials 1 --no-file-output --verbose");
  {
    infomap::test::ScopedLogCapture capture(captured);
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
  }
  infomap::test::checkRunSanity(im);

  CHECK(im.codelength() == doctest::Approx(3.371875026).epsilon(1e-8));
  CHECK(im.numTopModules() == 5);
  CHECK(im.maxTreeDepth() == 3);
  unsigned int leafModuleTops = 0;
  unsigned int nestedTops = 0;
  for (const auto& module : im.root()) {
    if (module.isLeafModule())
      ++leafModuleTops;
    else
      ++nestedTops;
  }
  CHECK(leafModuleTops == 3);
  CHECK(nestedTops == 2);
  CHECK(captured.str().find("prune: dissolved 1 modules, codelength 3.38583082 -> 3.371875026") != std::string::npos);
  // The reported total is the tree's, recomputed after the dissolve.
  CHECK(sumModuleCodelengths(im.root()) == doctest::Approx(im.codelength()));
}

TEST_CASE("Dissolving intermediate modules never mixes leaves with modules under one parent [fast][core][partition][tree]")
{
  for (const char* network : { "examples/networks/ninetriangles.net", "test/fixtures/networks/unbalanced_hierarchy.net" }) {
    InfomapWrapper im("--seed 123 --num-trials 2 --silent --no-file-output");
    im.readInputData(infomap::test::repoPath(network));
    im.run();
    for (const InfoNode& module : im.root().modules()) {
      const bool firstIsLeaf = module.firstChild()->isLeaf();
      for (const InfoNode& child : module)
        CHECK(child.isLeaf() == firstIsLeaf);
    }
  }
}

TEST_CASE("A NodePtr owns a node until it is in a tree, and again when it is taken out [fast][core][partition][tree][ownership]")
{
  // The address sanitizer sees a node that is destroyed twice, or not at all
  InfoNode root;
  InfoNode& module = root.addChild(NodePtr(new InfoNode({}, 10)));
  module.addChild(NodePtr(new InfoNode({}, 1)));
  module.addChild(NodePtr(new InfoNode({}, 2)));
  const NodePtr unused(new InfoNode({}, 3));

  auto children = module.takeChildren();
  REQUIRE(children.size() == 2);
  CHECK(module.isLeaf());
  root.addChild(std::move(children[1]));
  CHECK(childStateIds(root) == std::vector<unsigned int> { 10, 2 });
  CHECK(children[0]->stateId == 1); // Destroyed with the vector
}

TEST_CASE("InfoNode keeps its incoming edges when the source node is deleted [fast][core][partition][tree][ownership]")
{
  auto* source = new InfoNode({}, 10);
  InfoNode target({}, 20);
  source->addOutEdge(target, 0.5);

  CHECK(source->outDegree() == 1);
  CHECK(target.inDegree() == 1);

  delete source;

  CHECK(target.inDegree() == 1);
}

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

TEST_CASE("Soft cluster-data can be optimized away when it is suboptimal [fast][core][partition][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_single_module.clu"), false);

  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 1);

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("Hard cluster-data preserves the imposed coarse partition [fast][core][partition][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_two_modules.clu"), true);

  CHECK(im.numLeafNodes() == 2);
  CHECK(im.numTopModules() == 2);
  CHECK_FALSE(im.haveModules());

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("Hard cluster-data loaded during run preserves the imposed partition [fast][core][partition][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--cluster-data " + infomap::test::clusterFixturePath("twotriangles_two_modules.clu")));
  im.getConfig().clusterDataIsHard = true;
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("Embedded JSON path seeds the initial partition [fast][core][partition][json][columnar-contract]")
{
  // The embedded nodes[].path assigns three modules {1,2}, {3,4}, {5,6}.
  // With --no-infomap the result is exactly that imposed initial partition,
  // proving the embedded path fed initPartition during the trial.
  InfomapWrapper im(infomap::test::defaultFlags("--no-infomap"));
  im.readInputData(infomap::test::repoPath("test/fixtures/networks/json/twotriangles_paths.json"));

  im.run();

  CHECK(im.numTopModules() == 3);
  infomap::test::checkCanonicalPartition(im, { { 1, 2 }, { 3, 4 }, { 5, 6 } });
}

TEST_CASE("Hard cluster-data reinit and rerun stay stable on the same instance [fast][core][partition][lifecycle][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  auto runHardPartition = [&]() {
    im.m_search.initNetwork(im.network());
    initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_two_modules.clu"), true);

    CHECK(im.numLeafNodes() == 2);
    CHECK(im.numTopModules() == 2);
    CHECK_FALSE(im.haveModules());

    im.run();

    infomap::test::checkRunSanity(im);
    CHECK(im.numLeafNodes() == 6);
    CHECK(im.numTopModules() == 2);
    infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
  };

  runHardPartition();
  const auto firstPartition = infomap::test::canonicalPartition(im.getModules());
  const auto firstCodelength = im.codelength();
  const auto firstIndexCodelength = im.getIndexCodelength();

  runHardPartition();

  CHECK(infomap::test::canonicalPartition(im.getModules()) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  CHECK(im.getIndexCodelength() == doctest::Approx(firstIndexCodelength));
}
TEST_CASE("Hard cluster-data rerun preserves leaf metadata on the same instance [fast][core][partition][lifecycle][parser][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--meta-data-rate 2"));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.initMetaData(infomap::test::fixturePath("meta/twotriangles.meta"));

  auto runHardPartition = [&]() {
    im.m_search.initNetwork(im.network());
    initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_two_modules.clu"), true);

    CHECK(im.numLeafNodes() == 2);
    CHECK(im.numTopModules() == 2);
    CHECK_FALSE(im.haveModules());

    im.run();

    infomap::test::checkRunSanity(im);
    CHECK(im.numLeafNodes() == 6);
    for (auto* leaf : im.leafNodes()) {
      CHECK_FALSE(leaf->metaData().empty());
    }
  };

  runHardPartition();
  const auto firstPartition = infomap::test::canonicalPartition(im.getModules());
  const auto firstCodelength = im.codelength();
  const auto firstIndexCodelength = im.getIndexCodelength();

  runHardPartition();

  CHECK(infomap::test::canonicalPartition(im.getModules()) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  CHECK(im.getIndexCodelength() == doctest::Approx(firstIndexCodelength));
}
TEST_CASE("Consolidate modules preserves aggregated inter-module flow [fast][core][partition][tree]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());
  im.m_search.setActiveNetworkFromLeafs();
  im.m_search.initActivePartition();

  std::vector<unsigned int> modules { 0, 0, 0, 1, 1, 1 };
  im.m_search.m_optimizer->moveActiveNodesToPredefinedModules(modules);

  const auto expectedFlows = aggregatedInterModuleFlow(im.activeNetwork(), im.getConfig().isUndirectedClustering());
  REQUIRE(expectedFlows.size() == 1);

  im.m_search.consolidateModules(false);

  CHECK(im.numTopModules() == 2);
  CHECK(im.root().childDegree() == 2);
  CHECK(aggregatedModuleFlow(im.root(), im.getConfig().isUndirectedClustering()) == expectedFlows);
}

TEST_CASE("Invalid cluster-data fixtures fail deterministically [fast][core][partition][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  // An input error, so the CLI exits 2 rather than 7 (#1263).
  CHECK_THROWS_WITH_AS(
      initPartitionFromFile(im, infomap::test::clusterFixturePath("invalid_missing_module.clu"), false),
      "Couldn't parse node key and cluster id from line '1'",
      infomap::InfomapError);
  CHECK_THROWS_WITH_AS(
      initPartitionFromFile(im, infomap::test::clusterFixturePath("invalid_zero_path.tree"), false),
      "Invalid tree path '0:1' on line 1 ('0:1 0.1 \"A\" 1'). A path is positive integers separated by ':', such as 1:2:1.",
      infomap::InfomapError);
  for (const auto* name : { "invalid_missing_module.clu", "invalid_zero_path.tree", "missing.clu", "unknown.txt" }) {
    INFO(name);
    try {
      initPartitionFromFile(im, infomap::test::clusterFixturePath(name), false);
      FAIL("expected the cluster data to be rejected");
    } catch (const infomap::InfomapError& e) {
      CHECK(e.code() == infomap::ExitCode::InputError);
    }
  }
}

TEST_CASE("Invalid cluster-data failure does not poison later valid init on the same instance [fast][core][partition][parser][lifecycle]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  im.m_search.initNetwork(im.network());
  CHECK_THROWS_WITH_AS(
      initPartitionFromFile(im, infomap::test::clusterFixturePath("invalid_missing_module.clu"), false),
      "Couldn't parse node key and cluster id from line '1'",
      std::runtime_error);

  im.m_search.initNetwork(im.network());
  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_two_modules.clu"), false);

  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 2);
  CHECK(im.numLevels() == 2);

  im.run();

  infomap::test::checkRunSanity(im);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("Invalid tree cluster-data failure does not poison later valid tree init on the same instance [fast][core][partition][parser][lifecycle]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  im.m_search.initNetwork(im.network());
  CHECK_THROWS_WITH_AS(
      initPartitionFromFile(im, infomap::test::clusterFixturePath("invalid_zero_path.tree"), false),
      "Invalid tree path '0:1' on line 1 ('0:1 0.1 \"A\" 1'). A path is positive integers separated by ':', such as 1:2:1.",
      std::runtime_error);

  im.m_search.initNetwork(im.network());
  initPartitionFromFile(im, infomap::test::clusterFixturePath("twotriangles_three_level.tree"), false);

  CHECK(im.numLeafNodes() == 6);
  CHECK(im.numTopModules() == 2);
  CHECK(im.numLevels() == 3);
  CHECK(im.getMultilevelModules(false).size() == 6);

  im.run();

  infomap::test::checkRunSanity(im);
}

namespace {

  std::string scratchTreePath(const std::string& tag)
  {
    return std::string("infomap_test_issue247_") + tag + ".tree";
  }

  void writeAndCheckRoundTrip(InfomapWrapper& source, const std::string& networkPath, bool states, const std::string& tag)
  {
    const auto treePath = scratchTreePath(tag);
    source.writeTree(treePath, states);
    const auto expectedCodelength = source.codelength();
    const auto expectedIndexCodelength = source.getIndexCodelength();

    // --no-infomap: load tree and verify codelength matches the source.
    InfomapWrapper noInfomap(infomap::test::defaultFlags("--no-infomap --cluster-data " + treePath));
    noInfomap.readInputData(networkPath);
    noInfomap.run();
    infomap::test::checkApproxCodelength(noInfomap.codelength(), expectedCodelength);
    infomap::test::checkApproxCodelength(noInfomap.getIndexCodelength(), expectedIndexCodelength);
    infomap::test::checkRunSanity(noInfomap);

    // Continuing optimization: load tree and run; codelength must not regress
    // and the lifecycle must not crash or leak.
    InfomapWrapper continued(infomap::test::defaultFlags("--cluster-data " + treePath));
    continued.readInputData(networkPath);
    continued.run();
    CHECK(continued.codelength() <= expectedCodelength + 1e-9);
    infomap::test::checkRunSanity(continued);

    std::remove(treePath.c_str());
  }

} // namespace

TEST_CASE("Tree with rows that mix physical and state id columns fails deterministically [fast][core][partition][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  CHECK_THROWS_WITH_AS(
      initPartitionFromFile(im, infomap::test::clusterFixturePath("mixed_id_columns.tree"), false),
      "Mixed state and physical tree ids are not supported in line '1:2 0.5 \"2\" 2'.",
      std::runtime_error);
}

TEST_CASE("Tree with a repeated state id is refused, not linked into two modules [fast][core][partition][parser]")
{
  // The repeated state put one leaf into two modules, and a multi-level tree then
  // crashed in initTree (#1335).
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.m_search.initNetwork(im.network());

  try {
    initPartitionFromFile(im, infomap::test::clusterFixturePath("repeated_state_id.tree"), false);
    FAIL("expected the cluster data to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    CHECK(std::string(e.what()) == "State id 3 appears more than once in the tree, again on line 8 ('2:4 0.1 \"C\" 3 3'). A tree with state ids has one row per state node.");
  }

  // The run path reads the file once before the trials.
  InfomapWrapper run(infomap::test::defaultFlags("--no-infomap --cluster-data " + infomap::test::clusterFixturePath("repeated_state_id.tree")));
  run.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  CHECK_THROWS_AS(run.run(), infomap::InfomapError);
}

TEST_CASE("Tree round-trip reproduces codelength on a regular network [fast][core][partition][parser][lifecycle][columnar-contract]")
{
  auto baseline = infomap::test::makeRunningInfomap(
      [](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net")); },
      "--num-trials 5");

  writeAndCheckRoundTrip(*baseline, infomap::test::repoPath("examples/networks/ninetriangles.net"), false, "ninetriangles");
}

TEST_CASE("Tree round-trip reproduces codelength on a higher-order (states) network [fast][core][partition][parser][lifecycle][columnar-contract]")
{
  auto baseline = infomap::test::makeRunningInfomap(
      [](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath("examples/networks/states.net")); });

  // Physical-merged tree (column 4 = physical id).
  writeAndCheckRoundTrip(*baseline, infomap::test::repoPath("examples/networks/states.net"), false, "states_physical");
  // State-level tree (column 4 = state id, column 5 = physical id).
  writeAndCheckRoundTrip(*baseline, infomap::test::repoPath("examples/networks/states.net"), true, "states_state");
}

TEST_CASE("Tree round-trip reproduces codelength on a multilayer network [fast][core][partition][parser][lifecycle][columnar-contract]")
{
  auto baseline = infomap::test::makeRunningInfomap(
      [](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath("examples/networks/multilayer.net")); });

  // State-level tree carries layer ids; physical-merged tree on multilayer is
  // ambiguous when the same physical id appears in multiple layers, so we only
  // exercise the recoverable variant.
  writeAndCheckRoundTrip(*baseline, infomap::test::repoPath("examples/networks/multilayer.net"), true, "multilayer_state");
}

TEST_CASE("Tree cluster-data tolerates repeated reinit on the same higher-order instance [fast][core][partition][lifecycle][columnar-contract]")
{
  auto baseline = infomap::test::makeRunningInfomap(
      [](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath("examples/networks/states.net")); });

  const auto treePath = scratchTreePath("states_lifecycle_state");
  baseline->writeTree(treePath, true);

  InfomapWrapper im(infomap::test::defaultFlags("--num-trials 5 --cluster-data " + treePath));
  im.readInputData(infomap::test::repoPath("examples/networks/states.net"));
  im.run();

  infomap::test::checkRunSanity(im);
  const auto firstCodelength = im.codelength();

  im.run();
  infomap::test::checkRunSanity(im);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));

  std::remove(treePath.c_str());
}

TEST_CASE("No-infomap tree cluster-data reruns preserve loaded codelength [fast][core][partition][lifecycle][columnar-contract]")
{
  auto baseline = infomap::test::makeRunningInfomap(
      [](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net")); },
      "--num-trials 5");

  const auto treePath = scratchTreePath("ninetriangles_no_infomap_lifecycle");
  baseline->writeTree(treePath);
  const auto expectedCodelength = baseline->codelength();
  const auto expectedIndexCodelength = baseline->getIndexCodelength();

  InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --cluster-data " + treePath));
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();

  infomap::test::checkRunSanity(im);
  infomap::test::checkApproxCodelength(im.codelength(), expectedCodelength);
  infomap::test::checkApproxCodelength(im.getIndexCodelength(), expectedIndexCodelength);

  im.run();
  infomap::test::checkRunSanity(im);
  infomap::test::checkApproxCodelength(im.codelength(), expectedCodelength);
  infomap::test::checkApproxCodelength(im.getIndexCodelength(), expectedIndexCodelength);

  std::remove(treePath.c_str());
}

// Invariant: whenever Infomap ends up with a single top module, numNonTrivialTopModules()
// must be 0. Before the fix in partition(), the one-level fallback path (triggered when
// the found codelength is worse than the one-level codelength) left m_numNonTrivialTopModules
// at its pre-fallback value instead of recalculating it.
TEST_CASE("numNonTrivialTopModules is zero when all nodes are in one module [fast][core][partition][columnar-contract]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  // Complete graph K5 — no community structure, one-level codelength is optimal.
  // The optimizer converges directly to one module without needing the codelength-comparison
  // fallback, so this test covers the invariant rather than the specific fallback code path.
  im.addLink(1, 2);
  im.addLink(1, 3);
  im.addLink(1, 4);
  im.addLink(1, 5);
  im.addLink(2, 3);
  im.addLink(2, 4);
  im.addLink(2, 5);
  im.addLink(3, 4);
  im.addLink(3, 5);
  im.addLink(4, 5);
  im.run();

  CHECK(im.numTopModules() == 1);
  CHECK(im.numNonTrivialTopModules() == 0);
  CHECK(im.codelength() == doctest::Approx(im.getOneLevelCodelength()));
  infomap::test::checkRunSanity(im);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3, 4, 5 } });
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

TEST_CASE("--num-threads bounds parallel-trials workers without changing the result [fast][core][threads]")
{
  // Parallel trials reseed per trial (seed = base + trialIndex), so the result is
  // invariant to the worker count. --num-threads only bounds how many workers run.
  // Therefore a 1-thread budget and a 4-thread budget must produce the same best
  // result, which confirms omp_set_num_threads(B) propagates into the worker pool
  // without altering the per-trial RNG sequence.
  const char* baseFlags = "--parallel-trials --num-trials 4 --seed 123 --no-file-output --silent";
  InfomapWrapper oneThread(std::string("--num-threads 1 ") + baseFlags);
  InfomapWrapper fourThreads(std::string("--num-threads 4 ") + baseFlags);
  for (InfomapWrapper* im : { &oneThread, &fourThreads }) {
    im->addLink(0, 1);
    im->addLink(1, 2);
    im->addLink(2, 0);
    im->addLink(2, 3);
    im->addLink(3, 4);
    im->addLink(4, 5);
    im->addLink(5, 3);
    im->run();
  }
  CHECK(oneThread.codelength() == doctest::Approx(fourThreads.codelength()));
  CHECK(oneThread.numTopModules() == fourThreads.numTopModules());
}

// Light smoke test for the offset path: both offset-0 and offset-1 should
// converge to a valid positive codelength on a small network.
// Full split-then-merge determinism (sharded+merged == single run) is
// verified in Phase F.
TEST_CASE("--trial-offset produces a valid codelength [fast][core][partition][sharding]")
{
  const char* baseFlags = "--seed 123 --num-trials 1 --silent --no-file-output";
  for (const char* flags : { baseFlags, "--seed 123 --num-trials 1 --silent --no-file-output --trial-offset 1" }) {
    InfomapWrapper im(flags);
    im.addLink(0, 1);
    im.addLink(1, 2);
    im.addLink(2, 0);
    im.addLink(2, 3);
    im.addLink(3, 4);
    im.addLink(4, 5);
    im.addLink(5, 3);
    im.run();
    CHECK(im.codelength() > 0.0);
    infomap::test::checkRunSanity(im);
  }
}

TEST_CASE("Sharding-mode serial reseed makes trial i reproducible by global index [fast][core][merge]")
{
  auto runTrialAt = [](unsigned int offset) {
    // Sharding mode is active because --trial-offset > 0, which triggers the
    // per-trial reseed (seed = base + global index). No files are written, so
    // the test is portable and needs no cleanup.
    InfomapWrapper im("--silent --seed 99 --num-trials 1 --trial-offset " + std::to_string(offset)
                      + " --no-file-output");
    im.addLink(0, 1);
    im.addLink(1, 2);
    im.addLink(2, 0);
    im.addLink(2, 3);
    im.addLink(3, 4);
    im.addLink(4, 5);
    im.addLink(5, 3);
    im.run();
    return im.codelength();
  };
  // Two single-trial shards at the SAME global index must give identical codelength
  CHECK(runTrialAt(2) == doctest::Approx(runTrialAt(2)));
  // ...and the path runs without error at a nonzero offset.
  CHECK(runTrialAt(5) > 0.0);
}

// The per-trial seed contract (#905): trial i of a run is the trial with seed
// base + trialOffset + i, whichever mode produced it, and nothing that only
// affects output may change which trials run.
//
// These need a network whose trials actually differ. A plain cycle has many
// near-degenerate partitions -- where the module boundaries fall depends on the
// random visit order -- so its per-trial codelengths spread out. The shipped
// fixtures all converge to the same optimum on every trial and would satisfy
// every check below vacuously.
namespace seedcontract {

constexpr unsigned int numCycleNodes = 60;
constexpr unsigned int numTrials = 8;
constexpr unsigned int baseSeed = 3;

std::vector<double> runCycle(const std::string& flags)
{
  InfomapWrapper im("--silent --no-file-output " + flags);
  for (unsigned int i = 0; i < numCycleNodes; ++i) {
    im.addLink(i, (i + 1) % numCycleNodes);
  }
  im.run();
  return im.codelengths();
}

std::string seedAndTrials(unsigned long seed, unsigned int trials)
{
  return "--seed " + std::to_string(seed) + " --num-trials " + std::to_string(trials);
}

} // namespace seedcontract

TEST_CASE("Every trial is reproducible from the seed reported for it [fast][core][partition][sharding][merge]")
{
  using namespace seedcontract;

  const auto sequential = runCycle(seedAndTrials(baseSeed, numTrials));
  REQUIRE(sequential.size() == numTrials);
  // Precondition: the trials differ, so a broken seeding regime can be detected
  // at all. Without it every comparison below would pass on any implementation.
  REQUIRE(std::set<double>(sequential.begin(), sequential.end()).size() > 1);

  SUBCASE("a standalone run at seed base+i reproduces trial i")
  {
    // Before the fix the default serial path ran one continuous RNG stream
    // through all trials, so the seed reported for trial i named a seed that
    // trial never used.
    for (unsigned int i = 0; i < numTrials; ++i) {
      const auto standalone = runCycle(seedAndTrials(baseSeed + i, 1));
      REQUIRE(standalone.size() == 1);
      CHECK(standalone[0] == doctest::Approx(sequential[i]));
    }
  }

  SUBCASE("a shard at global index i reproduces trial i")
  {
    // Sharded serial trials used to reseed only the engine and leave
    // Config::seedToRandomNumberGenerator at the base seed, so every
    // sub-Infomap of the recursive partition kept seeding from the base.
    for (unsigned int i = 0; i < numTrials; ++i) {
      const auto shard = runCycle(seedAndTrials(baseSeed, 1) + " --trial-offset " + std::to_string(i));
      REQUIRE(shard.size() == 1);
      CHECK(shard[0] == doctest::Approx(sequential[i]));
    }
  }

  SUBCASE("--parallel-trials runs the same trials as the sequential path")
  {
    const auto parallel = runCycle(seedAndTrials(baseSeed, numTrials) + " --parallel-trials");
    REQUIRE(parallel.size() == numTrials);
    for (unsigned int i = 0; i < numTrials; ++i) {
      CHECK(parallel[i] == doctest::Approx(sequential[i]));
    }
  }

  SUBCASE("shards partition the sequential run's trials")
  {
    // The equivalence interfaces/python/source/workflows/hpc.md promises: any
    // partition of [0, N) reproduces the trials of a single --num-trials N run.
    std::vector<double> merged;
    for (unsigned int offset = 0; offset < numTrials; offset += 2) {
      const auto shard = runCycle(seedAndTrials(baseSeed, 2) + " --trial-offset " + std::to_string(offset));
      REQUIRE(shard.size() == 2);
      merged.insert(merged.end(), shard.begin(), shard.end());
    }
    REQUIRE(merged.size() == numTrials);
    for (unsigned int i = 0; i < numTrials; ++i) {
      CHECK(merged[i] == doctest::Approx(sequential[i]));
    }
  }

  SUBCASE("the contract survives a base seed wider than the engine")
  {
    // Every route into the RNG takes unsigned int (BasicRandom's constructor,
    // Random::seed from reseed and from a sub-Infomap), so the engine only
    // ever sees the low 32 bits of Config::seedToRandomNumberGenerator. Where
    // that field is wider, the narrowing has to stay uniform, or the seed a run
    // reports would name a trial it cannot reproduce.
    //
    // Guarded because the field is `unsigned long`, whose width is not fixed:
    // 64-bit on LP64 (Linux, macOS), 32-bit on LLP64 (Windows). On Windows it is
    // exactly the engine's width, no seed above UINT_MAX is representable, and
    // there is nothing here to test.
    if (sizeof(unsigned long) > sizeof(unsigned int)) {
      // Derived rather than written as a literal or a shift: `1ul << 32` is
      // undefined where unsigned long is 32 bits, even on the branch not taken.
      const unsigned long twoPow32 = static_cast<unsigned long>(std::numeric_limits<unsigned int>::max()) + 1ul;
      // Straddles the wrap: trial 2 lands on 2^32 and narrows to engine seed 0.
      const unsigned long wideBase = twoPow32 - 2ul;

      const auto wide = runCycle(seedAndTrials(wideBase, numTrials));
      REQUIRE(wide.size() == numTrials);
      REQUIRE(std::set<double>(wide.begin(), wide.end()).size() > 1);

      for (unsigned int i = 0; i < numTrials; ++i) {
        const auto standalone = runCycle(seedAndTrials(wideBase + i, 1));
        REQUIRE(standalone.size() == 1);
        CHECK(standalone[0] == doctest::Approx(wide[i]));
      }

      // The aliasing the width mismatch implies, pinned so it stays deliberate:
      // seeds congruent mod 2^32 are the same run.
      const auto low = runCycle(seedAndTrials(1ul, 1));
      const auto aliased = runCycle(seedAndTrials(1ul + twoPow32, 1));
      REQUIRE(low.size() == 1);
      REQUIRE(aliased.size() == 1);
      CHECK(aliased[0] == doctest::Approx(low[0]));
    }
  }
}

TEST_CASE("Hierarchical partition is invariant to the OpenMP thread count [fast][core][partition][threads]")
{
  // The recursive partition runs sub-modules as parallel tasks. Results must
  // not depend on task scheduling: sub-Infomaps re-seed from the config seed,
  // so every module's partition is execution-order independent, and per-module
  // statistics are aggregated in a fixed order. Lock that guarantee in by
  // comparing a multi-level run at 1 thread against one at several threads.
  auto runHierarchical = [&]() {
    // ninetriangles yields a three-level solution, giving the recursive
    // phase real hierarchy to check.
    InfomapWrapper im("--seed 1 --num-trials 1 --silent");
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    infomap::test::checkRunSanity(im);
    // Precondition: multi-level, so the recursive phase actually ran and the
    // invariance comparison below is meaningful.
    REQUIRE(im.maxTreeDepth() > 2);
    return std::make_tuple(im.getMultilevelModules(false), im.codelength(), im.getIndexCodelength());
  };

#ifdef _OPENMP
  const int previousMaxThreads = omp_get_max_threads();
  omp_set_num_threads(1);
#endif
  const auto serialResult = runHierarchical();

#ifdef _OPENMP
  omp_set_num_threads(4); // Any count >= 2 exercises the task-graph scheduling
#endif
  const auto parallelResult = runHierarchical();

#ifdef _OPENMP
  omp_set_num_threads(previousMaxThreads);
#endif

  CHECK(std::get<0>(parallelResult) == std::get<0>(serialResult));
  // Exact equality on purpose: the task graph preserves floating-point
  // aggregation order, so the codelengths must match bitwise.
  CHECK(std::get<1>(parallelResult) == std::get<1>(serialResult));
  CHECK(std::get<2>(parallelResult) == std::get<2>(serialResult));
}

TEST_CASE("The recursive search finds all levels of a large nested network [fast][core][partition]")
{
  // Two halves of 1280 nodes: cliques of five nodes in a tree where four parts at each level
  // form a ring. The recursion passes over the cliques, which cannot be split.
  constexpr unsigned int cliqueSize = 5;
  constexpr unsigned int numNodes = 2 * 256 * cliqueSize;
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  for (unsigned int first = 0; first < numNodes; first += cliqueSize) {
    for (unsigned int i = 0; i < cliqueSize; ++i) {
      for (unsigned int j = i + 1; j < cliqueSize; ++j)
        im.addLink(first + i, first + j, 1.0);
    }
  }
  // The first rings are strong, so the two-level search ends with whole rings of cliques
  double weight = 3.0;
  for (unsigned int partSize = cliqueSize; partSize < numNodes / 2; partSize *= 4) {
    for (unsigned int first = 0; first < numNodes; first += partSize) {
      const unsigned int parent = first - first % (4 * partSize);
      im.addLink(first + partSize / 2, parent + (first - parent + partSize) % (4 * partSize) + partSize / 2, weight);
    }
    weight *= 0.3;
  }
  im.addLink(0, numNodes / 2, 0.1);
  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.maxTreeDepth() > 3);
  std::map<const InfoNode*, std::set<unsigned int>> cliquesOf;
  double sumCodelength = 0.0;
  for (InfoNode& node : im.root().postOrder()) {
    if (node.isLeaf())
      cliquesOf[node.parent()].insert(node.stateId / cliqueSize);
    else
      sumCodelength += im.m_search.calcCodelength(node);
  }
  CHECK(cliquesOf.size() == numNodes / cliqueSize);
  for (const auto& cliques : cliquesOf)
    CHECK(cliques.second.size() == 1);
  infomap::test::checkApproxCodelength(im.codelength(), sumCodelength);
}

TEST_CASE("Tuning starts from the modules that moving the nodes there gives [fast][core][partition]")
{
  // The check is in the search itself, in builds with invariant checks. The search for super
  // modules leaves out teleportation that the search within them counts, so go through both.
  constexpr unsigned int numNodes = 1000;
  for (const bool withStates : { false, true }) {
    for (const std::string flags : { "", "--directed", "--directed --recorded-teleportation", "--directed --recorded-teleportation --to-nodes", "--entropy-corrected", "--preferred-number-of-modules 5" }) {
      CAPTURE(withStates);
      CAPTURE(flags);
      InfomapWrapper im("--silent --num-trials 2 --no-file-output " + flags);
      std::mt19937 draw(5);
      if (withStates) {
        for (unsigned int i = 0; i < numNodes; ++i)
          im.addStateNode(i, i / 2);
      }
      // Groups of 10 in groups of 100
      for (unsigned int i = 0; i < numNodes; ++i) {
        for (unsigned int k = 0; k < 4; ++k)
          im.addLink(i, i - i % 10 + draw() % 10, 1.0);
        im.addLink(i, i - i % 100 + draw() % 100, 1.0);
        if (i % 4 == 0)
          im.addLink(i, draw() % numNodes, 1.0);
      }
      im.run();
      infomap::test::checkRunSanity(im);
    }
  }
}

TEST_CASE("Aggregation stops at the first pass that merges nothing [fast][core][partition]")
{
  // A slightly negative single-node threshold makes every rescoring of an unchanged
  // partition count as an improvement, which is what metadata rescoring drift did in
  // #1134. Only the no-merge stop in findTopModulesRepeatedly then ends the aggregation loop;
  // without it this run never returns.
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.getConfig().minimumSingleNodeCodelengthImprovement = -1e-12;
  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() > 1);
}

// Open bugs found by the fuzz_cluster target (#1171), stated as what should happen and
// marked should_fail, so each turns red when its bug is fixed. When one is fixed, drop
// its marker here and its entry in isKnownFinding() in test/fuzz/fuzz_cluster.cpp.

// Nodes 1 and 10 of ninetriangles, in different triangles, as one hard module: a search
// left free puts them in different modules.
bool hardModuleKept(const std::map<unsigned int, unsigned int>& partition)
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.getConfig().clusterDataIsHard = true;
  infomap::test::setInitialPartition(im, partition);
  im.run();
  std::map<unsigned int, const InfoNode*> parentOf;
  for (const InfoNode& node : im.root().leafNodes())
    parentOf[node.stateId] = node.parent();
  return parentOf.at(1) == parentOf.at(10);
}

TEST_CASE("Hard cluster-data keeps a hard module together [fast][core][partition]")
{
  std::map<unsigned int, unsigned int> partition { { 1, 1 }, { 10, 1 } };
  for (unsigned int node = 2; node <= 27; ++node) {
    if (node != 10)
      partition[node] = node;
  }
  CHECK(hardModuleKept(partition));
}

// The nodes a hard partition leaves out get modules of their own, as in a soft one, and
// the modules it names are kept whole. initPartition used to pass `hard` on only when every
// node had a module, so the search split them.
TEST_CASE("Hard cluster-data that leaves nodes out keeps a hard module together (#1206) [fast][core][partition]")
{
  CHECK(hardModuleKept({ { 1, 1 }, { 10, 1 } })); // the other 25 nodes left out
}

// With three triangles of ninetriangles as hard modules, the recursive search ends above
// the super-level tree. Restoring that tree by node id under a hard partition, whose leaves
// are the collapsed hard modules, gave a tree with a node 0 and without node 14, and a crash
// at exit.
TEST_CASE("A search over hard cluster-data returns every node once (#1206) [fast][core][partition]")
{
  for (const bool complete : { false, true }) {
    CAPTURE(complete);
    std::map<unsigned int, unsigned int> partition { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 }, { 7, 3 }, { 8, 3 }, { 9, 3 } };
    if (complete) {
      for (unsigned int node = 10; node <= 27; ++node)
        partition[node] = node;
    }
    InfomapWrapper im(infomap::test::defaultFlags());
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.getConfig().clusterDataIsHard = true;
    infomap::test::setInitialPartition(im, partition);
    im.run();
    std::map<unsigned int, const InfoNode*> parentOf;
    unsigned int numLeaves = 0;
    for (const InfoNode& node : im.root().leafNodes()) {
      parentOf[node.stateId] = node.parent();
      ++numLeaves;
    }
    CHECK(numLeaves == 27);
    REQUIRE(parentOf.size() == 27);
    CHECK(parentOf.begin()->first == 1);
    CHECK(parentOf.rbegin()->first == 27);
    for (unsigned int first : { 1, 4, 7 }) {
      CHECK(parentOf.at(first) == parentOf.at(first + 1));
      CHECK(parentOf.at(first) == parentOf.at(first + 2));
    }
  }
}

// The same run must not end above the super-level tree, which -FF stops at with the same
// seed. Without the super-level fallback under a hard partition it ended at 2.918 bits
// with five top modules, above the super-level tree's 2.860 bits with three.
TEST_CASE("A search over hard cluster-data ends no higher than its super-level tree [fast][core][partition]")
{
  for (const bool complete : { false, true }) {
    CAPTURE(complete);
    std::map<unsigned int, unsigned int> partition { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 }, { 7, 3 }, { 8, 3 }, { 9, 3 } };
    if (complete) {
      for (unsigned int node = 10; node <= 27; ++node)
        partition[node] = node;
    }
    auto run = [&](const std::string& extraFlags) {
      InfomapWrapper im(infomap::test::defaultFlags(extraFlags));
      im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
      im.getConfig().clusterDataIsHard = true;
      infomap::test::setInitialPartition(im, partition);
      im.run();
      return im.codelength();
    };
    const double superLevelCodelength = run("-FF");
    CHECK(run("") <= superLevelCodelength + 1e-10);
  }
}

// With meta data the restored tree is scored by the meta map equation, which collects
// the meta data from the leaves. A collapsed hard module has no meta data of its own,
// only its nodes' collected, so this threw "A node is missing meta data".
TEST_CASE("A search over hard cluster-data with meta data ends no higher than its super-level tree [fast][core][partition]")
{
  for (const bool complete : { false, true }) {
    CAPTURE(complete);
    std::map<unsigned int, unsigned int> partition { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 }, { 7, 3 }, { 8, 3 }, { 9, 3 } };
    if (complete) {
      for (unsigned int node = 10; node <= 27; ++node)
        partition[node] = node;
    }
    auto run = [&](const std::string& extraFlags) {
      InfomapWrapper im("--seed 1 --num-trials 1 --silent --meta-data-rate 1 " + extraFlags);
      im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
      for (unsigned int node = 1; node <= 27; ++node)
        im.addMetaData(node, static_cast<int>(node % 2));
      im.getConfig().clusterDataIsHard = true;
      infomap::test::setInitialPartition(im, partition);
      im.run();
      return im.codelength();
    };
    const double superLevelCodelength = run("-FF");
    CHECK(run("") <= superLevelCodelength + 1e-10);
  }
}

// Restoring the super-level tree re-initialises the objective's network-level terms for the
// top modules. The next trial started from the leaves on those terms, so its search tracked
// a codelength off by a constant: on this 60-node cycle with --seed 3 on libc++, trial 2
// started at 3.571 bits instead of 7.907 and ended its two-level search at -0.509 bits.
// Every trial starts from the same singleton partition, so each must start where the first
// trial, fresh from init(), did. Trial 2 must also track what a run of its seed alone does
// (#1284). Seeds reach different trees on different standard libraries (#342), and few of
// them fall back on this cycle, so this sweeps them.
TEST_CASE("A trial after a restored super-level tree tracks the leaf network's codelength (#1284) [fast][core][partition]")
{
  const auto runCycle = [](const std::string& flags) {
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      InfomapWrapper im("--no-file-output -vv " + flags);
      for (unsigned int node = 0; node < 60; ++node)
        im.addLink(node, (node + 1) % 60);
      im.run();
    }
    return captured.str();
  };
  // The tracked codelength before and after the first pass of each trial.
  const auto firstPasses = [](const std::string& log) {
    std::vector<std::pair<double, double>> passes;
    const std::regex pass(R"(iter 1: codelength [^=]*= ([0-9.e+-]+) -> [^=]*= ([0-9.e+-]+),)");
    for (std::sregex_iterator it(log.begin(), log.end(), pass), end; it != end; ++it)
      passes.emplace_back(std::stod((*it)[1].str()), std::stod((*it)[2].str()));
    return passes;
  };

  // The first seed whose trial 1 falls back to the super-level tree (#837).
  unsigned int seed = 1;
  std::string log;
  for (; seed <= 200; ++seed) {
    log = runCycle("--seed " + std::to_string(seed) + " --num-trials 2");
    const auto trial2 = log.find("Trial 2/2");
    REQUIRE(trial2 != std::string::npos);
    if (log.rfind("restoring it", trial2) != std::string::npos)
      break;
  }
  REQUIRE(seed <= 200);
  INFO("seed " << seed << "\n" << log);

  const auto passes = firstPasses(log);
  REQUIRE(passes.size() == 2);
  CHECK(passes[1].first == doctest::Approx(passes[0].first).epsilon(1e-9));

  // Trial seeds are the base seed plus the trial index.
  const auto alone = firstPasses(runCycle("--seed " + std::to_string(seed + 1) + " --num-trials 1"));
  REQUIRE(alone.size() == 1);
  CHECK(passes[1].second == doctest::Approx(alone[0].second).epsilon(1e-9));
}

// The hard modules are leaves while the run scores the tree, and restoreHardPartition
// then gives them back their nodes, so the run scores the tree again after that. A hard
// module directly under the root, as every one is under --no-infomap, stays a module.
// It used to be replaced by its nodes there, which left a one-level tree reported at the
// index codebook of the hard modules alone, and a module that held a single hard module
// was reported without that module's codebook. 2.320730357 is what the triangles {1,2,3}
// and {4,5,6} score as soft cluster data under --no-infomap.
TEST_CASE("Hard cluster-data under --no-infomap keeps its modules and their codelength (#1207) [fast][core][partition]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--no-infomap"));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.getConfig().clusterDataIsHard = true;
  im.setInitialPartition({ 1, 2, 3, 4, 5, 6 }, { 1, 1, 1, 2, 2, 2 });
  im.run();
  CHECK(im.numTopModules() == 2); // was 6 leaves under the root
  CHECK(im.codelength() == doctest::Approx(2.320730357)); // was 1 bit
}

TEST_CASE("A search over hard cluster-data reports the codelength of its tree (#1207) [fast][core][partition]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.getConfig().clusterDataIsHard = true;
  // The search joins {4} and {5,6} and leaves {1,2,3} alone in its module.
  im.setInitialPartition({ 1, 2, 3, 4, 5, 6 }, { 1, 1, 1, 2, 3, 3 });
  im.run();
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
  CHECK(im.codelength() == doctest::Approx(2.320730357)); // was 1.256687717
}

namespace {

// Runs a hard partition of ninetriangles, from `clusterData` or, if empty, from the paths
// in `network`. Returns the codelength and whether nodes 1 and 10, in different
// triangles, end up in one module.
std::pair<double, bool> runHardNineTriangles(const std::string& network, const std::string& clusterData)
{
  InfomapWrapper im(infomap::test::defaultFlags(clusterData.empty() ? "" : "--cluster-data " + clusterData));
  im.readInputData(network);
  im.getConfig().clusterDataIsHard = true;
  im.run();
  std::map<unsigned int, const InfoNode*> parentOf;
  for (const InfoNode& node : im.root().leafNodes())
    parentOf[node.stateId] = node.parent();
  return { im.codelength(), parentOf.at(1) == parentOf.at(10) };
}

// Nodes 1 and 10 in one module and every other node alone, in each of the three formats.
struct HardNineTrianglesFiles {
  std::string clu = "hard_1244.clu";
  std::string tree = "hard_1244.tree";
  std::string json = "hard_1244.json";

  HardNineTrianglesFiles()
  {
    std::ofstream cluOut(clu);
    std::ofstream treeOut(tree);
    std::ofstream jsonOut(json);
    cluOut << "1 1\n10 1\n";
    treeOut << "1:1 0 \"1\" 1\n1:2 0 \"10\" 10\n";
    // The nodes in id order, as the .net file has them, so the search visits them in
    // the same order.
    jsonOut << R"({"format": "infomap-network", "version": "1.0", "nodes": [)";
    unsigned int module = 2;
    for (unsigned int node = 1; node <= 27; ++node) {
      jsonOut << (node == 1 ? "" : ", ") << R"({"id": )" << node << R"(, "path": [)" << (node == 1 || node == 10 ? 1 : node + 100) << "]}";
      if (node == 1 || node == 10)
        continue;
      cluOut << node << " " << node + 100 << "\n";
      treeOut << module << ":1 0 \"" << node << "\" " << node << "\n";
      ++module;
    }
    jsonOut << R"(], "edges": [)";
    std::ifstream links(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    std::string line;
    const char* separator = "";
    while (std::getline(links, line)) {
      if (line.empty() || line[0] == '#')
        continue;
      std::istringstream fields(line);
      unsigned int source = 0;
      unsigned int target = 0;
      double weight = 1.0;
      fields >> source >> target;
      if (!(fields >> weight))
        weight = 1.0;
      jsonOut << separator << R"({"source": )" << source << R"(, "target": )" << target << R"(, "weight": )" << weight << "}";
      separator = ", ";
    }
    jsonOut << "]}\n";
  }

  ~HardNineTrianglesFiles()
  {
    std::remove(clu.c_str());
    std::remove(tree.c_str());
    std::remove(json.c_str());
  }
};

} // namespace

// A hard partition from a one-level tree is kept as the same partition from a .clu file
// is. initTree has no hard partition, so the tree ran as a soft seed and the search put
// 1 and 10 in different modules.
TEST_CASE("Hard cluster-data from a .tree file is kept as from a .clu file (#1244) [fast][core][partition]")
{
  const HardNineTrianglesFiles files;
  const auto network = infomap::test::repoPath("examples/networks/ninetriangles.net");
  const auto fromClu = runHardNineTriangles(network, files.clu);
  const auto fromTree = runHardNineTriangles(network, files.tree);
  CHECK(fromClu.second);
  CHECK(fromTree.second);
  CHECK(fromTree.first == doctest::Approx(fromClu.first));
}

// Embedded JSON paths take the same route as a .tree file.
TEST_CASE("Hard cluster-data from embedded JSON paths is kept as from a .clu file (#1244) [fast][core][partition]")
{
  const HardNineTrianglesFiles files;
  const auto fromClu = runHardNineTriangles(infomap::test::repoPath("examples/networks/ninetriangles.net"), files.clu);
  const auto fromJson = runHardNineTriangles(files.json, "");
  CHECK(fromJson.second);
  CHECK(fromJson.first == doctest::Approx(fromClu.first));
}

// Which level of a deeper tree a hard partition would keep is not defined, so the tree
// is refused.
TEST_CASE("Hard cluster-data from a tree with sub-modules is rejected (#1244) [fast][core][partition]")
{
  const std::string tree = "hard_deep_1244.tree";
  {
    std::ofstream out(tree);
    out << "1:1:1 0 \"1\" 1\n1:1:2 0 \"2\" 2\n1:2:1 0 \"3\" 3\n2:1:1 0 \"4\" 4\n2:1:2 0 \"5\" 5\n2:1:3 0 \"6\" 6\n";
  }
  InfomapWrapper im(infomap::test::defaultFlags("--cluster-data " + tree));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.getConfig().clusterDataIsHard = true;
  try {
    im.run();
    FAIL("expected a hard partition from a deeper tree to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    CHECK(std::string(e.what()).find("must be one level deep") != std::string::npos);
  }
  std::remove(tree.c_str());
}

// On a state network, a search from a three-level tree seed removes the sub-modules and
// ends with states 1 and 4, both of physical node 1, in one module. That module was a
// module of modules in the seed, and only leaf modules got their physical nodes, so the
// run scored it 1 bit as if its states were separate nodes. The tree read back with
// --no-infomap scores it 2/3 bit, as a module that codes one physical node with flow 1/3
// should be (#1209).
TEST_CASE("Fuzz finding: a search on a state network from a tree seed reports the codelength of its tree (#1209) [fast][core][partition]")
{
  const std::string tree = "fuzz_states_seed.tree";
  {
    std::ofstream out(tree);
    out << "1:1:1 0 \"a\" 1\n";
  }
  InfomapWrapper im(infomap::test::defaultFlags("--seed 1 --cluster-data " + tree));
  im.readInputData(infomap::test::repoPath("examples/networks/states.net"));
  im.run();
  std::remove(tree.c_str());
  // States 1 and 4 together, every other state alone, scored with --no-infomap.
  CHECK(im.codelength() == doctest::Approx(4.251629167)); // was 4.584962501
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
// The regularized multilayer objective has its own copy of the code #1209 is about.
TEST_CASE("A regularized multilayer search from a deep tree seed reports the codelength of its tree [fast][core][partition]")
{
  const std::string input = infomap::test::repoPath("examples/networks/multilayer_intra.net");
  const std::string flags = "--regularized --seed 1";
  const std::string tree = "regularized_multilayer_seed.tree";
  const std::string result = "regularized_multilayer_result.tree";

  std::vector<std::array<unsigned int, 3>> leafs; // state, physical node, layer
  {
    InfomapWrapper im(infomap::test::defaultFlags(flags + " --no-infomap"));
    im.readInputData(input);
    im.run();
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it)
      leafs.push_back({ it->stateId, it->physicalId, it->layerId });
  }
  {
    std::ofstream out(tree);
    for (std::size_t i = 0; i < leafs.size(); ++i)
      out << (i % 2 + 1) << ':' << (i / 2 % 2 + 1) << ':' << (i + 1) << " 0 \"n\" " << leafs[i][0] << ' ' << leafs[i][1] << ' ' << leafs[i][2] << '\n';
  }

  InfomapWrapper im(infomap::test::defaultFlags(flags + " --cluster-data " + tree));
  im.readInputData(input);
  im.run();
  const double reported = im.codelength();
  im.writeTree(result, true);

  InfomapWrapper readBack(infomap::test::defaultFlags(flags + " --no-infomap --cluster-data " + result));
  readBack.readInputData(input);
  readBack.run();
  std::remove(tree.c_str());
  std::remove(result.c_str());
  CHECK(reported == doctest::Approx(readBack.codelength()).epsilon(1e-6));
}
#endif

// Under undirected flow, --recorded-teleportation does not change what the search charges:
// ninetriangles reports 3.371875026 with or without it. A tree of three or more levels
// built by initTree -- a .tree read as cluster data, or the deep seed of a search -- used to
// get the recorded-teleportation terms on top of the undirected link flow, so a module of
// modules did not balance and the tree read back scored 4.200546623 (#1210). #1194 made
// recorded teleportation a no-op where nothing teleports.
TEST_CASE("Fuzz finding: undirected --recorded-teleportation balances module flow in a tree read as cluster data (#1210) [fast][core][partition]")
{
  const std::string tree = "fuzz_recorded_deep.tree";
  {
    std::ofstream out(tree);
    out << "1:1:1 0 \"A\" 1\n1:1:2 0 \"B\" 2\n1:1:3 0 \"C\" 3\n1:2:1 0 \"D\" 4\n1:2:2 0 \"E\" 5\n1:2:3 0 \"F\" 6\n";
  }
  InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --recorded-teleportation --cluster-data " + tree));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  bool balanced = true;
  try {
    im.run();
  } catch (const infomap::InfomapError&) {
    balanced = false; // the invariants, in builds that have them
  }
  std::remove(tree.c_str());
  if (balanced) {
    for (const InfoNode& node : im.root().modules()) {
      if (node.isRoot())
        continue;
      double sumEnter = 0.0;
      double sumExit = 0.0;
      for (const InfoNode& child : node) {
        sumEnter += child.data.enterFlow;
        sumExit += child.data.exitFlow;
      }
      if (std::abs((sumExit - node.data.exitFlow) - (sumEnter - node.data.enterFlow)) > 1e-9)
        balanced = false;
    }
  }
  CHECK(balanced);
}

// A tree row whose path does not start with a number (`x`, `:1`) was read as an empty
// path, and initTree then read its first element: a segfault in a release build. Other
// malformed paths were cut short or misread without a word.
TEST_CASE("A tree row whose path is not positive integers separated by ':' is rejected (#1208) [fast][core][partition][parser]")
{
  for (const std::string ext : { "tree", "ftree" }) {
    const std::string tree = "malformed_tree_path." + ext;
    for (const std::string badPath : { "x", ":1", "1:", "1::2", "1:x", "1.2", "0", "1:0", "-1", "+1", "1:-2", "4294967296" }) {
      CAPTURE(ext);
      CAPTURE(badPath);
      {
        std::ofstream out(tree);
        out << "# path flow name node_id\n1:1 0.5 \"A\" 1\n" << badPath << " 0.5 \"B\" 2\n";
      }
      infomap::ClusterMap clusterMap;
      CHECK_THROWS_WITH_AS(clusterMap.readClusterData(tree),
                           ("Invalid tree path '" + badPath + "' on line 3 ('" + badPath + " 0.5 \"B\" 2'). A path is positive integers separated by ':', such as 1:2:1.").c_str(),
                           std::runtime_error);
    }
    {
      std::ofstream out(tree);
      out << "1:1 0.5 \"A\" 1\n2:10:4294967295 0.5 \"B\" 2\n";
    }
    infomap::ClusterMap clusterMap;
    clusterMap.readClusterData(tree);
    REQUIRE(clusterMap.treePaths().size() == 2);
    CHECK(clusterMap.treePaths()[0].path == infomap::Path { 1, 1 });
    CHECK(clusterMap.treePaths()[1].path == infomap::Path { 2, 10, 4294967295u });

    // A multilayer row whose layer and node are not in the network is skipped, but
    // its path is still checked.
    {
      std::ofstream out(tree);
      out << "x 0.5 \"B\" 1 1 1\n";
    }
    const std::map<unsigned int, std::map<unsigned int, unsigned int>> noStates;
    CHECK_THROWS_AS(clusterMap.readClusterData(tree, &noStates), std::runtime_error);
    std::remove(tree.c_str());
  }
}

TEST_CASE("A tree row with a flow or an id that cannot be read is refused [fast][core][partition][parser]")
{
  const std::map<unsigned int, std::map<unsigned int, unsigned int>> layerNodeToStateId { { 1, { { 2, 7 } } } };
  const auto read = [&](const std::string& row, bool isMultilayer = false) {
    const auto path = infomap::test::tempFilePath("infomap_unreadable_number.tree");
    {
      std::ofstream out(path);
      out << row << "\n";
    }
    infomap::ClusterMap clusterMap;
    try {
      clusterMap.readClusterData(path, isMultilayer ? &layerNodeToStateId : nullptr);
    } catch (...) {
      std::remove(path.c_str());
      throw;
    }
    std::remove(path.c_str());
    return clusterMap;
  };

  for (const char* row : { "1:1 0.5 \"A b\" 2", "1:1 5e-1 \"A\" 2  ", "1:1 1e-310 \"A\" 2", "1:1 .5\"A\"2", "1:1 0.5 \"A\" 2 # note", "1:1 0.5 \"#1\" 2#note", "1:1 0.5 \"A\" 2\r" }) {
    CAPTURE(row);
    const auto clusterMap = read(row);
    REQUIRE(clusterMap.treePaths().size() == 1);
    CHECK(clusterMap.treePaths()[0].nodeId == 2);
    CHECK(clusterMap.treePaths()[0].idType == infomap::TreeLeafIdType::physical);
  }
  CHECK(read("1:1 0.5 \"A\" 3 2").treePaths()[0].idType == infomap::TreeLeafIdType::state);
  CHECK(read("1:1 0.5 \"A\" 3 2 1", true).treePaths()[0].nodeId == 7);

  for (const char* row : { "1:1 abc \"A\" 2", "1:1 0,5 \"A\" 2", "1:1 0.5x \"A\" 2", "1:1 0x1p-3 \"A\" 2", "1:1 \"A\" 2", "1:1" }) {
    CAPTURE(row);
    CHECK_THROWS_WITH_AS(read(row), doctest::Contains("Couldn't parse node flow"), std::runtime_error);
  }
  for (const char* row : { "1:1 0.5 \"A\" 2.5", "1:1 0.5 \"A\" -1", "1:1 0.5 \"A\" two", "1:1 0.5 \"A\" 4294967296", "1:1 0.5 \"A\" 3 2.5", "1:1 0.5 \"A\" 3 -1", "1:1 0.5 \"A\" 3 two" }) {
    CAPTURE(row);
    CHECK_THROWS_WITH_AS(read(row), doctest::Contains("Can't parse node id"), std::runtime_error);
  }
  for (const char* row : { "1:1 0.5 \"A\" 3 2 1.5", "1:1 0.5 \"A\" 3 2 -1", "1:1 0.5 \"A\" 3 2 one" }) {
    CAPTURE(row);
    CHECK_THROWS_WITH_AS(read(row, true), doctest::Contains("Can't parse layer id"), std::runtime_error);
  }
}

TEST_CASE("A clu row with a flow or an id that cannot be read is refused [fast][core][partition][parser]")
{
  const std::map<unsigned int, std::map<unsigned int, unsigned int>> layerNodeToStateId { { 1, { { 2, 7 } } } };
  const auto read = [&](const std::string& row, bool isMultilayer = false) {
    const auto path = infomap::test::tempFilePath("infomap_unreadable_number.clu");
    {
      std::ofstream out(path);
      out << row << "\n";
    }
    infomap::ClusterMap clusterMap;
    try {
      clusterMap.readClusterData(path, isMultilayer ? &layerNodeToStateId : nullptr);
    } catch (...) {
      std::remove(path.c_str());
      throw;
    }
    std::remove(path.c_str());
    return clusterMap;
  };

  for (const char* row : { "2 1", "2 1 # note", "2 1 0.5", "2 1 0.5#note", "2 1 0.5 9", "2 1 0.5\r" }) {
    CAPTURE(row);
    CHECK(read(row).partition().nodeIds == std::vector<unsigned int> { 2 });
  }
  CHECK(read("3 1 0.5 2 1", true).partition().nodeIds == std::vector<unsigned int> { 7 });

  for (const char* row : { "2 1 abc", "2 1 0,5", "2 1 0.5x", "2 1 0x1p-3" }) {
    CAPTURE(row);
    CHECK_THROWS_WITH_AS(read(row), doctest::Contains("Couldn't parse node flow"), std::runtime_error);
  }
  for (const char* row : { "3 1 0.5 2.5 1", "3 1 0.5 -1 1", "3 1 0.5 two 1" }) {
    CAPTURE(row);
    CHECK_THROWS_WITH_AS(read(row, true), doctest::Contains("Can't parse node id"), std::runtime_error);
  }
  for (const char* row : { "3 1 0.5 2 1.5", "3 1 0.5 2 -1" }) {
    CAPTURE(row);
    CHECK_THROWS_WITH_AS(read(row, true), doctest::Contains("Can't parse layer id"), std::runtime_error);
  }
}

// A blank line in a CRLF file reaches the readers as "\r". The .clu reader failed on it
// as "Couldn't parse node key and cluster id from line ''" and the tree readers as
// "Couldn't parse tree path".
TEST_CASE("Cluster data readers skip whitespace-only lines, also with CRLF line endings [fast][core][partition][parser]")
{
  const auto clu = infomap::test::tempFilePath("infomap_blank_lines.clu");
  {
    std::ofstream out(clu, std::ios::binary);
    out << "# node_id module\r\n1 1\r\n\r\n2 1\r\n \r\n3 2\r\n\r\n";
  }
  infomap::ClusterMap cluMap;
  cluMap.readClusterData(clu);
  CHECK(cluMap.partition().nodeIds == std::vector<unsigned int> { 1, 2, 3 });
  CHECK(cluMap.partition().moduleIds == std::vector<unsigned int> { 1, 1, 2 });
  std::remove(clu.c_str());

  for (const std::string ext : { "tree", "ftree" }) {
    CAPTURE(ext);
    const auto tree = infomap::test::tempFilePath("infomap_blank_lines." + ext);
    {
      std::ofstream out(tree, std::ios::binary);
      out << "# path flow name node_id\r\n1:1 0.5 \"A\" 1\r\n\r\n1:2 0.25 \"B\" 2\r\n\t\r\n2:1 0.25 \"C\" 3\r\n\r\n";
    }
    infomap::ClusterMap treeMap;
    treeMap.readClusterData(tree);
    REQUIRE(treeMap.treePaths().size() == 3);
    CHECK(treeMap.treePaths()[2].path == infomap::Path { 2, 1 });
    std::remove(tree.c_str());
  }
}

} // namespace

// Modules of single nodes score 0 on the meta-data term, so on this network the search
// ended with every node in its own module at 2.982 bits, above the one-level codelength
// of 2.790 bits, and the fallback to one module skipped trivial modules (#1320).
TEST_CASE("A meta-data search ending at singleton modules falls back to one module (#1320) [fast][core][partition][columnar-contract]")
{
  for (const unsigned int seed : { 1u, 2u, 3u, 5u, 10u }) {
    for (const unsigned int numTrials : { 1u, 5u }) {
      CAPTURE(seed);
      CAPTURE(numTrials);
      InfomapWrapper im(infomap::test::withTestEngine("--directed --silent --no-file-output --seed " + std::to_string(seed) + " --num-trials " + std::to_string(numTrials)));
      const std::vector<std::pair<unsigned int, unsigned int>> links {
        { 1, 1 }, { 1, 2 }, { 1, 3 }, { 3, 3 }, { 3, 4 }, { 1, 4 }, { 2, 1 }, { 2, 2 }, { 2, 3 }, { 4, 2 }, { 4, 3 }, { 2, 4 }
      };
      for (const auto& link : links)
        im.addLink(link.first, link.second);
      im.addMetaData(1, 2);
      im.addMetaData(2, 1);
      im.addMetaData(3, 1);
      im.addMetaData(4, 2);
      im.run();
      CHECK(im.getOneLevelCodelength() == doctest::Approx(2.789582133).epsilon(1e-9));
      CHECK(im.codelength() <= im.getOneLevelCodelength() + 1e-10);
      CHECK(im.numTopModules() == 1);
      // The components describe the one-module tree too, not the singletons it replaced.
      CHECK(im.getIndexCodelength() == doctest::Approx(0.0).epsilon(1e-12));
      CHECK(im.getMetaCodelength() == doctest::Approx(0.950257077719).epsilon(1e-9));
      CHECK(im.getCodelength() == doctest::Approx(im.codelength()).epsilon(1e-12));
    }
  }
}
