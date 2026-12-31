#include "vendor/doctest.h"

#include "Infomap.h"
#include "core/ColumnarBoundaryFlow.h"
#include "core/ColumnarLeafLevel.h"
#include "core/ColumnarTeleportSums.h"
#include "network/MemoryTeleportation.h"
#include "search/PartitionTree.h"

#include "TestUtils.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using infomap::InfomapWrapper;

// --inner-parallelization only engages on an active network of at least
// minNetworkSizeForInnerParallelization (10,000) nodes. This directed planted
// partition is exactly that large: groups
// of 40 nodes, each node with four random draws inside its group (self-links
// skipped, repeats kept) and one link to a random node anywhere.
void addInnerParallelThresholdNetwork(InfomapWrapper& im)
{
  const unsigned int groupSize = 40;
  const unsigned int numNodes = 10000;
  std::mt19937 rng(17);
  for (unsigned int source = 0; source < numNodes; ++source) {
    const unsigned int groupStart = source - source % groupSize;
    for (unsigned int k = 0; k < 4; ++k) {
      unsigned int target = groupStart + rng() % groupSize;
      if (target != source)
        im.addLink(source, target);
    }
    im.addLink(source, rng() % numNodes);
  }
}

enum class ThresholdInput { links,
                            states,
                            metaData,
                            multilayer };

// The threshold network's links read as each kind of input the columnar engine takes.
void addThresholdInput(InfomapWrapper& im, ThresholdInput input)
{
  const unsigned int numNodes = 10000;
  if (input == ThresholdInput::multilayer) {
    // Five layers over 2,000 physical nodes: the groups of 40 lie within a layer.
    std::mt19937 rng(17);
    for (unsigned int source = 0; source < numNodes; ++source) {
      const unsigned int groupStart = source - source % 40;
      for (unsigned int k = 0; k < 5; ++k) {
        const unsigned int target = k < 4 ? groupStart + rng() % 40 : rng() % numNodes;
        if (target != source)
          im.addMultilayerLink(source / 2000 + 1, source % 2000, target / 2000 + 1, target % 2000);
      }
    }
    return;
  }
  if (input == ThresholdInput::states) {
    for (unsigned int state = 0; state < numNodes; ++state)
      im.addStateNode(state, state % 2500);
  }
  addInnerParallelThresholdNetwork(im);
  if (input == ThresholdInput::metaData) {
    for (unsigned int node = 0; node < numNodes; ++node)
      im.addMetaData(node, static_cast<int>(node / 200 % 7));
  }
}

struct ColumnarInnerParallelRun {
  std::map<unsigned int, std::vector<unsigned int>> modules;
  std::vector<double> codelengths;
  unsigned long threadsUsed = 0;
};

ColumnarInnerParallelRun runColumnarInnerParallel(ThresholdInput input, const std::string& flags)
{
  const std::string reportPath = "columnar_inner_parallel_report.json";
  std::remove(reportPath.c_str());
  InfomapWrapper im(infomap::test::defaultFlags("--directed --columnar --inner-parallelization --no-file-output --timing-json " + reportPath + " " + flags));
  addThresholdInput(im, input);
  im.run();
  infomap::test::checkRunSanity(im);
  if (input == ThresholdInput::metaData)
    CHECK(im.getMetaCodelength() > 0.0);

  const auto report = nlohmann::json::parse(infomap::test::readTextFile(reportPath));
  std::remove(reportPath.c_str());
  return { im.getMultilevelModules(true), im.codelengths(), report.at("threads_used").get<unsigned long>() };
}

TEST_CASE("Columnar inner parallelization returns the same partition at any thread count, whatever the options and the input [fast][core][flow][openmp]")
{
  // Moves are priced ahead of the sweep, side by side, and settled in the order of the sweep. That is
  // one loop for all levels, flow models and corrections, so none of these may fall back to one thread
  // or depend on how many there are.
  struct Case {
    ThresholdInput input;
    std::string flags;
  };
  for (const Case& c : {
           Case { ThresholdInput::links, "" },
           Case { ThresholdInput::links, "--two-level" },
           Case { ThresholdInput::links, "--flow-model undirected" },
           Case { ThresholdInput::links, "--two-level --recorded-teleportation" },
           Case { ThresholdInput::links, "--two-level --preferred-number-of-modules 200" },
           Case { ThresholdInput::links, "--regularized" },
           Case { ThresholdInput::links, "--entropy-corrected" },
           Case { ThresholdInput::links, "--non-redundant" },
           Case { ThresholdInput::states, "" },
           Case { ThresholdInput::states, "--two-level" },
           Case { ThresholdInput::states, "--regularized" },
           Case { ThresholdInput::metaData, "" },
           Case { ThresholdInput::multilayer, "" },
       }) {
    CAPTURE(static_cast<int>(c.input));
    CAPTURE(c.flags);
    const auto oneThread = runColumnarInnerParallel(c.input, "--num-threads 1 " + c.flags);
    const auto fourThreads = runColumnarInnerParallel(c.input, "--num-threads 4 " + c.flags);

    CHECK(oneThread.modules == fourThreads.modules);
    CHECK(oneThread.codelengths == fourThreads.codelengths);
    CHECK(oneThread.threadsUsed == 1);
#ifdef _OPENMP
    CHECK(fourThreads.threadsUsed > 1); // moves were priced ahead, by a team
#else
    CHECK(fourThreads.threadsUsed == 1);
#endif
  }
}

TEST_CASE("Columnar inner parallelization finds the same trials with and without parallel trials [fast][core][flow][openmp]")
{
  // The switch selects the search, so a trial worker has to keep it.
  for (const auto input : { ThresholdInput::links, ThresholdInput::states }) {
    CAPTURE(static_cast<int>(input));
    const auto oneByOne = runColumnarInnerParallel(input, "--num-threads 4 --num-trials 3");
    const auto together = runColumnarInnerParallel(input, "--num-threads 4 --num-trials 3 --parallel-trials");

    REQUIRE(oneByOne.codelengths.size() == 3);
    CHECK(oneByOne.codelengths == together.codelengths);
    CHECK(oneByOne.modules == together.modules);
  }
}

TEST_CASE("Columnar inner parallelization reports the codelength of its partition [fast][core][flow][openmp]")
{
  // A move priced ahead is checked against the moves settled before it, so no stale
  // price enters the reported codelength: it is the partition's own, as the
  // tree engine computes it.
  for (const std::string flags : {
           "",
           "--recorded-teleportation",
           "--entropy-corrected",
           "--preferred-number-of-modules 200",
       }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags("--directed --two-level --tune-iteration-limit 1 --no-file-output --columnar --inner-parallelization --num-threads 4 " + flags));
    addInnerParallelThresholdNetwork(im);
    im.run();
    infomap::test::checkRunSanity(im);
    const auto modules = im.getModules();

    InfomapWrapper check(infomap::test::defaultFlags("--directed --two-level --no-infomap " + flags));
    addInnerParallelThresholdNetwork(check);
    infomap::test::setInitialPartition(check, modules);
    check.run();

    CHECK(check.getModules() == modules);
    infomap::test::checkApproxCodelength(check.codelength(), im.codelength(), 1e-9);
    infomap::test::checkApproxCodelength(check.getIndexCodelength(), im.getIndexCodelength(), 1e-9);
  }
}

// The columnar leaf level has the enter and exit flow of each node as the flow calculator stores it:
// that of its links and, when the run records teleportation, its teleport exit t(1 - w) and enter
// (T - t)w. The two have to agree on when that part is stored, and the stored flow has to come from the
// links as they are scaled. rawdir with --recorded-teleportation, which has no teleportation, and
// --regularized with --markov-time are where that is easy to get wrong.
TEST_CASE("Columnar leaf: total enter and exit flow is the leaf's own link plus teleport flow under every flow option (#1194, #1189) [fast][core][flow]")
{
  const auto check = [](const std::string& network, const std::string& flags, bool undirectedClustering) {
    INFO(network << " " << flags);
    InfomapWrapper im(infomap::test::defaultFlags("--columnar --num-trials 1 " + flags));
    im.readInputData(infomap::test::repoPath("examples/networks/" + network));
    im.run();
    const auto leaf = infomap::makeColumnarLeafLevel(im.network(), im.getConfig());
    REQUIRE(leaf.n == static_cast<int>(im.numLeafNodes()));
    const bool tele = im.getConfig().recordsTeleportation();
    double totalTele = 0.0;
    for (int i = 0; i < leaf.n; ++i)
      totalTele += leaf.teleFlow[i];
    for (int i = 0; i < leaf.n; ++i) {
      double outFlow = 0.0;
      double inFlow = 0.0;
      for (int e = leaf.outStart[i]; e < leaf.outStart[i + 1]; ++e)
        outFlow += leaf.outFlow[e];
      for (int e = leaf.inStart[i]; e < leaf.inStart[i + 1]; ++e)
        inFlow += leaf.inFlow[e];
      // An undirected link crosses either way with half its flow.
      double exitFlow = undirectedClustering ? (outFlow + inFlow) / 2 : outFlow;
      double enterFlow = undirectedClustering ? (outFlow + inFlow) / 2 : inFlow;
      if (tele) {
        exitFlow += leaf.teleFlow[i] * (1.0 - leaf.teleWeight[i]);
        enterFlow += (totalTele - leaf.teleFlow[i]) * leaf.teleWeight[i];
      }
      CHECK(std::abs(leaf.exit[i] - exitFlow) < 1e-12);
      CHECK(std::abs(leaf.enter[i] - enterFlow) < 1e-12);
    }
  };
  for (const char* flags : { "-d", "-d --recorded-teleportation", "-d --markov-time 2", "-d --regularized", "-d --regularized --markov-time 2", "-d --regularized --markov-time 0.5", "-d --regularized --variable-markov-time", "--flow-model undirdir --recorded-teleportation", "--flow-model outdirdir --recorded-teleportation", "--flow-model rawdir --recorded-teleportation", "--flow-model outdirdir --regularized", "--flow-model rawdir --regularized" })
    check("modular_wd.net", flags, false);
  for (const char* flags : { "", "--recorded-teleportation", "--regularized", "--regularized --markov-time 2", "--variable-markov-time" })
    check("modular_w.net", flags, true);

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  // Regularized multilayer flow teleports within the layer of the walker (#828). So there is no global
  // teleport flow, and each leaf has one entry for its layer: exit t(W_l - w) and enter (T_l - t)w with
  // the totals of the layer. The link part is the out and in flow of the leaf also when the clustering is
  // undirected: the walk is calculated on the directed state network, so the two directions of a link
  // have different flow.
  const auto checkLayered = [](const std::string& network, const std::string& flags) {
    INFO(network << " " << flags);
    InfomapWrapper im(infomap::test::defaultFlags("--columnar --num-trials 1 " + flags));
    im.readInputData(infomap::test::repoPath("examples/networks/" + network));
    im.run();
    const auto leaf = infomap::makeColumnarLeafLevel(im.network(), im.getConfig());
    REQUIRE(leaf.n == static_cast<int>(im.numLeafNodes()));
    REQUIRE(leaf.layerStart.size() == static_cast<std::size_t>(leaf.n) + 1);
    std::map<int, double> layerFlow, layerWeight;
    for (std::size_t k = 0; k < leaf.layerId.size(); ++k) {
      layerFlow[leaf.layerId[k]] += leaf.layerTeleFlow[k];
      layerWeight[leaf.layerId[k]] += leaf.layerTeleWeight[k];
    }
    CHECK(layerFlow.size() > 1);
    for (int i = 0; i < leaf.n; ++i) {
      CHECK(leaf.teleFlow[i] == 0.0);
      REQUIRE(leaf.layerStart[i + 1] - leaf.layerStart[i] == 1);
      const int k = leaf.layerStart[i];
      const int l = leaf.layerId[k];
      double outFlow = 0.0;
      double inFlow = 0.0;
      for (int e = leaf.outStart[i]; e < leaf.outStart[i + 1]; ++e)
        outFlow += leaf.outFlow[e];
      for (int e = leaf.inStart[i]; e < leaf.inStart[i + 1]; ++e)
        inFlow += leaf.inFlow[e];
      double exitFlow = outFlow;
      double enterFlow = inFlow;
      exitFlow += leaf.layerTeleFlow[k] * (layerWeight[l] - leaf.layerTeleWeight[k]);
      enterFlow += (layerFlow[l] - leaf.layerTeleFlow[k]) * leaf.layerTeleWeight[k];
      CHECK(std::abs(leaf.exit[i] - exitFlow) < 1e-12);
      CHECK(std::abs(leaf.enter[i] - enterFlow) < 1e-12);
    }
  };
  for (const char* network : { "multilayer_intra.net", "multilayer_intra_inter.net" }) {
    checkLayered(network, "--regularized");
    checkLayered(network, "--regularized --directed");
  }
#endif
}

TEST_CASE("Columnar: the teleportation between modules in many layers follows moves and merges [fast][core][flow][columnar]")
{
  // With this many modules and layers each module has a list of its layers, and with few it is a table
  for (const int numLayers : { 5, 1500 }) {
    CAPTURE(numLayers);
    constexpr int numUnits = 1000;
    infomap::ColumnarLevel units;
    units.n = numUnits;
    for (auto* column : { &units.flow, &units.enter, &units.exit, &units.teleFlow, &units.teleWeight })
      column->assign(numUnits, 0.0);
    units.outStart.assign(numUnits + 1, 0);
    units.inStart.assign(numUnits + 1, 0);
    std::mt19937 random(7);
    const auto below = [&](int n) { return static_cast<int>(random() % static_cast<unsigned int>(n)); };
    units.layerStart.push_back(0);
    for (int unit = 0; unit < numUnits; ++unit) {
      std::set<int> layers;
      while (layers.size() < 3)
        layers.insert(below(unit < 50 ? 5 : numLayers)); // The first units have layers in common
      for (const int layer : layers) {
        units.layerId.push_back(layer);
        units.layerTeleFlow.push_back(below(100) / 100.0);
        units.layerTeleWeight.push_back(below(100) / 50.0 - 1.0);
      }
      units.layerStart.push_back(static_cast<int>(units.layerId.size()));
    }
    std::vector<int> moduleOf(numUnits);
    std::iota(moduleOf.begin(), moduleOf.end(), 0);

    const auto expected = [&](int a, int b) {
      std::map<int, std::array<double, 4>> layers; // Flow and weight in a, and in b
      for (int unit = 0; unit < numUnits; ++unit) {
        for (int k = units.layerStart[unit]; k < units.layerStart[unit + 1]; ++k) {
          for (const int side : { 0, 1 }) {
            if (moduleOf[static_cast<std::size_t>(unit)] != (side == 0 ? a : b))
              continue;
            auto& sums = layers[units.layerId[k]];
            sums[static_cast<std::size_t>(2 * side)] += units.layerTeleFlow[k];
            sums[static_cast<std::size_t>(2 * side + 1)] += units.layerTeleWeight[k];
          }
        }
      }
      double sum = 0.0;
      for (const auto& layer : layers)
        sum += layer.second[0] * layer.second[3] + layer.second[2] * layer.second[1];
      return sum;
    };

    infomap::TeleportSums sums;
    sums.reset(infomap::ColumnarBoundaryFlow::forLeaves(units, false, true), units);
    for (int unit = 10; unit < 50; ++unit) {
      sums.move(units, unit, unit, unit % 10);
      moduleOf[static_cast<std::size_t>(unit)] = unit % 10;
    }
    sums.merge(8, 3);
    sums.merge(9, 3);
    std::replace(moduleOf.begin(), moduleOf.end(), 8, 3);
    std::replace(moduleOf.begin(), moduleOf.end(), 9, 3);
    for (int a = 0; a < 8; ++a) {
      for (int b = 0; b < a; ++b)
        CHECK(sums.betweenModules(a, b) == doctest::Approx(expected(a, b)).epsilon(1e-10));
      CHECK(sums.between(units, 60 + a, a) == doctest::Approx(expected(60 + a, a)).epsilon(1e-10));
    }
    CHECK(sums.betweenModules(8, 3) == doctest::Approx(0.0));
  }
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
// The layers that stand for the teleportation of a memory network add up to what it is between each two
// states: to those that remember where it starts, or to any state of a node where none does
TEST_CASE("Columnar: the layers of a memory network give the teleportation between its states [fast][core][flow][mem]")
{
  // Few links, where each physical node is remembered by few, and many, where most are
  for (const unsigned int numLinks : { 40u, 400u }) {
    CAPTURE(numLinks);
    const unsigned int numPhysicalNodes = 8;
    std::mt19937 random(3);
    InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized --no-infomap"));
    // Few states of some physical nodes and many of others
    for (unsigned int state = 0; state < 40; ++state)
      im.addStateNode(state, state < numPhysicalNodes ? state : random() % (1 + random() % numPhysicalNodes));
    for (unsigned int link = 0; link < numLinks; ++link)
      im.addLink(random() % 40, random() % 40, 1.0 + random() % 3);
    im.run();

    REQUIRE(im.network().memoryTeleportation() != nullptr);
    const auto& teleportation = *im.network().memoryTeleportation();
    const auto& states = teleportation.states();
    const auto numStates = static_cast<unsigned int>(states.size());
    std::set<std::array<unsigned int, 2>> isRemembered; // The first node by a state of the second
    for (unsigned int state = 0; state < numStates; ++state) {
      for (const auto& memory : teleportation.memoriesOf(state))
        isRemembered.insert({ memory.physicalNode, states[state].physicalNode });
    }

    const auto ofNetwork = infomap::makeColumnarLeafLevel(im.network(), im.getConfig());
    const auto ofTree = infomap::makeColumnarLeafLevel(im.search().tree().moduleTree());
    for (const auto* units : { &ofNetwork, &ofTree }) {
      REQUIRE(units->layerStart.size() == numStates + 1);
      for (unsigned int from = 0; from < numStates; ++from) {
        for (unsigned int to = 0; to < numStates; ++to) {
          const unsigned int source = states[from].physicalNode;
          double share = isRemembered.count({ source, states[to].physicalNode }) == 0 ? states[to].weight : 0.0;
          for (const auto& memory : teleportation.memoriesOf(to))
            share += memory.physicalNode == source ? memory.weight : 0.0;
          double inLayers = 0.0;
          for (int i = units->layerStart[from]; i < units->layerStart[from + 1]; ++i) {
            for (int k = units->layerStart[to]; k < units->layerStart[to + 1]; ++k)
              inLayers += units->layerId[i] == units->layerId[k] ? units->layerTeleFlow[i] * units->layerTeleWeight[k] : 0.0;
          }
          CAPTURE(from);
          CAPTURE(to);
          CHECK(std::abs(inLayers - states[from].flow * share) < 1e-15);
        }
      }
    }
  }
}
#endif

// Markov time scales the link flow the map equation codes, not the flow of the network: the
// reported link flow is that of Markov time 1 (test/python/reference_flow.py). The branch
// stored the scaled flow in the network, so the output reported it, and --markov-time 0 left
// no link flow and failed as degenerate. The columnar leaf codes the scaled flow.
TEST_CASE("Columnar: Markov time scales the coded link flow and leaves the reported link flow at Markov time 1 [fast][core][flow]")
{
  const auto links = [](const std::string& network, const std::string& flags) {
    InfomapWrapper im(infomap::test::defaultFlags("--columnar --num-trials 1 " + flags));
    im.readInputData(infomap::test::repoPath("examples/networks/" + network));
    im.run();
    return im.getLinks(true);
  };
  for (const char* network : { "modular_wd.net", "modular_w.net" }) {
    for (const char* model : { "-d", "", "--flow-model undirdir", "-d --regularized" }) {
      const auto reference = links(network, model);
      for (const char* markov : { "--markov-time 0.5", "--markov-time 2", "--markov-time 0", "--variable-markov-time" }) {
        INFO(network << " " << model << " " << markov);
        const auto scaled = links(network, std::string(model) + " " + markov);
        REQUIRE(scaled.size() == reference.size());
        for (const auto& link : reference)
          CHECK(std::abs(scaled.at(link.first) - link.second) < 1e-12);
      }
    }
  }

  InfomapWrapper im(infomap::test::defaultFlags("--columnar --num-trials 1 -d --markov-time 2"));
  im.readInputData(infomap::test::repoPath("examples/networks/modular_wd.net"));
  im.run();
  const auto reported = im.getLinks(true);
  const auto leaf = infomap::makeColumnarLeafLevel(im.network(), im.getConfig());
  for (int i = 0; i < leaf.n; ++i) {
    for (int e = leaf.outStart[i]; e < leaf.outStart[i + 1]; ++e) {
      const auto source = im.network().nodeId(static_cast<unsigned int>(i));
      const auto target = im.network().nodeId(static_cast<unsigned int>(leaf.outTarget[e]));
      CHECK(std::abs(leaf.outFlow[e] - 2 * reported.at({ source, target })) < 1e-12);
    }
  }
}

} // namespace
