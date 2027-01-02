#include "vendor/doctest.h"

#include "Infomap.h"
#include "config/Config.h"
#include "flow/NetworkFlow.h"
#include "network/IdMap.h"
#include "network/LayerNodes.h"
#include "network/Network.h"
#include "network/InputFile.h"
#include "network/InputIdentity.h"
#include "network/InputNumbers.h"
#include "network/InputRows.h"
#include "network/NetworkInputParser.h"
#include "network/NetworkSink.h"
#include "network/NetworkSource.h"
#include "network/JsonNetworkInputParser.h"
#include "network/StateNetwork.h"
#include "output/RunMetadata.h"

#include "TestUtils.h"

#include <algorithm>
#include <array>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <thread>
#endif

namespace {

using infomap::Config;
using infomap::Network;

const infomap::input::NetworkInputOptions defaultInputOptions {};

struct FakeInputSink : infomap::input::NetworkSink {
  bool undirectedFlow = true;
  unsigned int matchableIds = 0;
  unsigned int bipartiteStartId = 0;

  std::vector<infomap::input::ParsedVertex> vertices;
  std::vector<infomap::input::ParsedStateNode> stateNodes;
  std::vector<infomap::input::ParsedLink> links;
  std::vector<infomap::input::ParsedMultilayerLink> multilayerLinks;
  std::vector<infomap::input::ParsedMultilayerIntraLink> intraLinks;
  std::vector<infomap::input::ParsedMultilayerInterLink> interLinks;
  std::vector<infomap::input::ParsedLink> bipartiteLinks;
  std::vector<std::vector<int>> metaDataRows;

  struct InitialPath {
    unsigned int id;
    std::vector<unsigned int> path;
    bool stateLevel;
  };
  std::vector<InitialPath> initialPaths;

  unsigned int numPhysicalNodes() const { return vertices.size(); }
  unsigned int numLinks() const { return links.size(); }
  unsigned int numIntraLayerLinks() const { return intraLinks.size() + countExplicitIntraLinks(); }
  unsigned int numInterLayerLinks() const { return interLinks.size() + countExplicitInterLinks(); }
  unsigned int numLayerLinks() const { return numIntraLayerLinks() + numInterLayerLinks(); }
  unsigned int numLayers() const { return 0; }
  unsigned int numMetaDataColumns() const { return metaDataRows.empty() ? 0 : metaDataRows.front().size(); }
  unsigned int numMetaDataRows() const { return metaDataRows.size(); }

  void onPhysicalNode(const infomap::input::ParsedVertex& vertex) override { vertices.push_back(vertex); }
  void onStateNode(const infomap::input::ParsedStateNode& stateNode) override { stateNodes.push_back(stateNode); }
  void onLink(const infomap::input::ParsedLink& link) override { links.push_back(link); }
  void onMultilayerLink(const infomap::input::ParsedMultilayerLink& link) override { multilayerLinks.push_back(link); }
  void onMultilayerIntraLink(const infomap::input::ParsedMultilayerIntraLink& link) override { intraLinks.push_back(link); }
  void onMultilayerInterLink(const infomap::input::ParsedMultilayerInterLink& link) override { interLinks.push_back(link); }
  void onBipartiteStart(unsigned int startId) override { bipartiteStartId = startId; }
  void onBipartiteLink(const std::string&, const infomap::input::ParsedLink& link) override { bipartiteLinks.push_back(link); }
  void onMetaData(unsigned int, const std::vector<int>& metaData) override { metaDataRows.push_back(metaData); }
  void onInitialPartitionPath(unsigned int id, const std::vector<unsigned int>& path, bool stateLevel) override { initialPaths.push_back({ id, path, stateLevel }); }

private:
  unsigned int countExplicitIntraLinks() const
  {
    unsigned int count = 0;
    for (const auto& link : multilayerLinks) {
      if (link.sourceLayer == link.targetLayer) {
        ++count;
      }
    }
    return count;
  }

  unsigned int countExplicitInterLinks() const
  {
    return multilayerLinks.size() - countExplicitIntraLinks();
  }
};

void parseNetworkFile(const std::string& path, FakeInputSink& sink, const infomap::input::NetworkInputOptions& options)
{
  infomap::InputFile file(path);
  infomap::input::parseNetworkInput(file, sink, options);
}

void parseJsonNetworkFile(const std::string& path, FakeInputSink& sink, const infomap::input::NetworkInputOptions& options)
{
  infomap::InputFile file(path);
  infomap::input::parseJsonNetworkInput(file, sink, options);
}

// What the parser reads from a file with this text
std::unique_ptr<FakeInputSink> parseNetworkText(const std::string& text)
{
  const auto path = infomap::test::tempFilePath("infomap_network_text.net");
  std::ofstream(path.c_str()) << text << "\n";
  auto sink = std::make_unique<FakeInputSink>();
  try {
    parseNetworkFile(path, *sink, defaultInputOptions);
  } catch (const std::runtime_error&) {
    std::remove(path.c_str());
    throw;
  }
  std::remove(path.c_str());
  return sink;
}

void parseMetaDataFile(const std::string& path, FakeInputSink& sink)
{
  infomap::InputFile file(path);
  infomap::input::parseMetaDataInput(file, sink);
}

TEST_CASE("Network aggregates duplicate links after finalize [fast][core]")
{
  Config config;
  config.silent = true;
  Network network(config);

  // Deferred dedup (mode A): addLink reports "accepted" (passed filters), not
  // "new-unique" -- aggregation happens in finalizeLinks().
  CHECK(network.addLink(1, 2, 1.0));
  CHECK(network.addLink(1, 2, 2.5));

  network.finalizeLinks();

  CHECK(network.numNodes() == 2);
  CHECK(network.numLinks() == 1); // aggregated
  CHECK(network.numAggregatedLinks() == 1);
  CHECK(network.sumLinkWeight() == doctest::Approx(3.5)); // occurrence sum (eager)
  // Aggregated CSR weight read straight from the consumed store (mode A no longer
  // derives outWeights).
  double mergedWeight = -1.0;
  network.forEachLink([&](unsigned int, unsigned int, double w) { mergedWeight = w; });
  CHECK(mergedWeight == doctest::Approx(3.5));
}

TEST_CASE("addLink rejects ill-defined weights [fast][core]")
{
  Config config;
  config.silent = true;
  Network network(config);

  // Negative, NaN and infinite weights are never valid for the map equation
  // (weights feed a flow distribution), so ingestion must reject them rather
  // than silently computing a meaningless result.
  CHECK_THROWS_AS(network.addLink(0, 1, -1.0), std::invalid_argument);
  CHECK_THROWS_AS(network.addLink(0, 1, std::numeric_limits<double>::quiet_NaN()), std::invalid_argument);
  CHECK_THROWS_AS(network.addLink(0, 1, std::numeric_limits<double>::infinity()), std::invalid_argument);
  CHECK_THROWS_AS(network.addLink(0, 1, -std::numeric_limits<double>::infinity()), std::invalid_argument);

  // No link survived rejection.
  CHECK(network.numLinks() == 0);

  // Zero-weight links are well-defined (no flow) and stay allowed -- they are
  // silently filtered by the weight threshold, not rejected.
  CHECK_FALSE(network.addLink(0, 1, 0.0));
  CHECK(network.numLinks() == 0);

  // A finite, positive weight is accepted as before.
  CHECK(network.addLink(0, 1, 2.0));
  network.finalizeLinks();
  CHECK(network.numLinks() == 1);
}

TEST_CASE("addNode and addStateNode reject ill-defined weights [fast][core]")
{
  Config config;
  config.silent = true;
  Network network(config);

  // The file readers refuse these node weights; the bindings add nodes through here.
  for (const double weight : { -1.0, -0.05, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() }) {
    CAPTURE(weight);
    CHECK_THROWS_WITH_AS(network.addNode(1, weight), doctest::Contains("Node weight must be finite and non-negative"), std::invalid_argument);
    CHECK_THROWS_AS(network.addNode(1, "a", weight), std::invalid_argument);
    CHECK_THROWS_AS(network.addStateNode(2, 1, weight), std::invalid_argument);
    CHECK_THROWS_AS(network.addStateNode(2, 1, "b", weight), std::invalid_argument);
  }
  CHECK(network.numNodes() == 0);
  CHECK(network.names().empty());

  // Zero and positive weights are accepted as before.
  CHECK(network.addNode(1, 0.0).second);
  CHECK(network.addStateNode(2, 1, 2.5).second);
}

TEST_CASE("Mode-A map APIs work: outWeights / removeLink [fast][core][csr]")
{
  Config config;
  config.silent = true;
  Network network(config);
  network.addLink(1, 2, 1.0);
  network.addLink(1, 3, 2.0);
  network.addLink(2, 3, 4.0);

  // outWeights() is derived on demand for the flat-buffer (mode-A) build, and
  // must finalize lazily -- no explicit finalizeLinks() call here.
  CHECK(network.outWeights().at(1) == doctest::Approx(3.0));
  CHECK(network.outWeights().at(2) == doctest::Approx(4.0));

  // removeLink materializes the nested map from CSR and removes the link.
  CHECK(network.numLinks() == 3);
  CHECK(network.removeLink(1, 2));
  CHECK(network.numLinks() == 2);
  CHECK_FALSE(network.removeLink(1, 2)); // already gone
  CHECK(network.outWeights().at(1) == doctest::Approx(2.0)); // 3.0 - 1.0
}

TEST_CASE("addLink after finalize re-merges via definalize, preserving FP order [fast][core][csr]")
{
  Config config;
  config.silent = true;
  Network network(config);
  network.addLink(1, 2, 0.1);
  network.addLink(1, 2, 0.2);
  network.finalizeLinks(); // (1,2) merged to (0.1 + 0.2)
  CHECK(network.numLinks() == 1);

  // addLink after finalize -> definalize() restores the buffer, appends, and a
  // later finalize re-sorts + re-merges (accumulate / addLink-after-run path).
  network.addLink(1, 2, 0.3);
  network.addLink(1, 3, 4.0);
  network.finalizeLinks();

  CHECK(network.numLinks() == 2);
  double w12 = -1.0, w13 = -1.0;
  network.forEachLink([&](unsigned int s, unsigned int t, double w) {
    if (network.nodeId(s) == 1 && network.nodeId(t) == 2) w12 = w;
    if (network.nodeId(s) == 1 && network.nodeId(t) == 3) w13 = w;
  });
  // The merged (0.1 + 0.2) is preserved as one occurrence, then + 0.3 in arrival
  // order -- bit-identical to merging all three occurrences in one pass.
  CHECK(w12 == ((0.1 + 0.2) + 0.3));
  CHECK(w13 == doctest::Approx(4.0));
}

TEST_CASE("clearLinks before finalize leaves no garbage counts [fast][core][csr]")
{
  Config config;
  config.silent = true;
  Network network(config);
  network.addLink(1, 2, 1.0);
  network.addLink(1, 2, 2.0); // duplicate: would aggregate on finalize
  network.addLink(3, 3, 1.0);
  network.addLink(3, 3, 1.0); // parallel self-link: also merged only on finalize
  network.clearLinks();       // cleared while still unfinalized (mode A)

  // A lazy finalize here must NOT rebuild from the cleared buffer or count its links
  // as aggregated.
  CHECK(network.numLinks() == 0);
  CHECK(network.numAggregatedLinks() == 0);
  // Nor keep the self-link occurrences, which made sumDegree() wrap around.
  CHECK(network.numSelfLinks() == 0);
  CHECK(network.sumDegree() == 0);
}

TEST_CASE("Self-links are counted as distinct links, also before finalize [fast][core][csr]")
{
  // numSelfLinks() feeds sumDegree() for the regularized prior, so it counts self-links
  // the way numLinks() counts links: after merging, finalizing on demand.
  Config config;
  config.silent = true;
  Network network(config);
  network.addLink(1, 1, 0.5);
  network.addLink(1, 1, 0.5);
  network.addLink(1, 2, 1.0);

  CHECK(network.numSelfLinks() == 1);
  CHECK(network.numLinks() == 2);
  CHECK(network.sumDegree() == 3);
}

TEST_CASE("Isolated/dangling node is in-bounds in mode-A CSR [fast][core][csr]")
{
  Config config;
  config.silent = true;
  Network network(config);
  network.addLink(1, 2, 1.0);
  network.addNode(9); // isolated node with the largest id -> last CSR index
  network.finalizeLinks();

  CHECK(network.numNodes() == 3);
  CHECK(network.numLinks() == 1);
  // The largest-id node sits at the last CSR index; outDegree()/isDangling()
  // read the end of its row and must stay in bounds.
  CHECK(network.isDangling(network.indexOfId(9)));
  CHECK(network.outDegree(network.indexOfId(9)) == 0);
  CHECK_FALSE(network.isDangling(network.indexOfId(1)));
  unsigned int emitted = 0;
  network.forEachLink([&](unsigned int, unsigned int, double) { ++emitted; });
  CHECK(emitted == 1); // the isolated node contributes no link
}

TEST_CASE("Network reads states fixture as higher-order input [fast][core]")
{
  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/states.net"));

  CHECK(network.haveMemoryInput());
  CHECK(network.numNodes() == 6);
  CHECK(network.numPhysicalNodes() == 5);
}

TEST_CASE("Network tracks deterministic multilayer state ids [fast][core][crash]")
{
  Config config;
  config.silent = true;
  config.matchableMultilayerIds = 3;
  Network network(config);

  network.addMultilayerLink({ 2, 1 }, { 1, 2 }, 1.0);
  network.addMultilayerLink({ 1, 2 }, { 2, 1 }, 1.0);

  CHECK(network.haveMemoryInput());
  CHECK(network.numNodes() == 2);
  CHECK(network.nodes().count(10) == 1);
  CHECK(network.nodes().count(17) == 1);
}

TEST_CASE("Network rejects malformed multilayer fixture lines [fast][core][parser]")
{
  Config config;
  config.silent = true;
  Network network(config);

  CHECK_THROWS_WITH_AS(
      network.readInputData(infomap::test::repoPath("test/fixtures/networks/invalid_multilayer.net")),
      "Can't parse multilayer link data from line '1 1 broken'",
      std::runtime_error);
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
TEST_CASE("Regularized flow refuses links given in two ways [fast][core][multilayer]")
{
  Network network(Config("--silent --directed --regularized", false));
  network.addMultilayerIntraLink(1, 1, 2, 1.0);
  network.addMultilayerLink({ 1, 1 }, { 2, 2 }, 1.0);
  CHECK_THROWS_WITH_AS(
      network.postProcessInputData(),
      doctest::Contains("Regularized multilayer flow requires all links to be given in the same way"),
      std::runtime_error);
}

TEST_CASE("The prior between layers spans the nodes that links between layers name [fast][core][multilayer]")
{
  // Layer 1 holds nodes 1 and 2, and node 1 is in layer 2 by a link to it there only
  for (const bool skipAbsentNodes : { false, true }) {
    CAPTURE(skipAbsentNodes);
    const std::string flags = std::string("--silent --directed --regularized") + (skipAbsentNodes ? " --multilayer-skip-absent-nodes" : "");
    for (const std::string given : { "intra and inter", "multilayer" }) {
      CAPTURE(given);
      Network network(Config(flags, false));
      if (given == "multilayer") {
        network.addMultilayerLink({ 1, 1 }, { 1, 2 }, 1.0);
        network.addMultilayerLink({ 1, 1 }, { 2, 1 }, 1.0);
      } else {
        network.addMultilayerIntraLink(1, 1, 2, 1.0);
        network.addMultilayerInterLink({ 1, 1 }, 2, 1.0);
      }
      network.postProcessInputData();
      CHECK(network.numNodes() == (skipAbsentNodes ? 3 : 4));
      CHECK(network.numLayers() == 2);
      CHECK(network.layerNodes().find({ 2, 1 }) != nullptr);
      CHECK((network.layerNodes().find({ 2, 2 }) == nullptr) == skipAbsentNodes);
    }
  }
}
#endif

TEST_CASE("multilayer-relax-to-self couples diagonal nodes in the simulated path [fast][core][multilayer]")
{
  // Directed so out-links are exactly as added (no undirected->directed expansion).
  Network network(Config("--silent --directed --multilayer-relax-to-self", false));
  // Layer 1: node 1 -> 2
  network.addMultilayerIntraLink(1, 1, 2, 1.0);
  network.addMultilayerIntraLink(1, 2, 1, 1.0);
  // Layer 2: node 1 has three out-neighbours
  network.addMultilayerIntraLink(2, 1, 2, 1.0);
  network.addMultilayerIntraLink(2, 1, 3, 1.0);
  network.addMultilayerIntraLink(2, 1, 4, 1.0);

  network.postProcessInputData();

  auto sid = [&](unsigned layer, unsigned phys) { return network.layerNodes().at({ layer, phys }); };
  const unsigned s11 = sid(1, 1);

  std::map<unsigned int, double> out; // target state id -> weight
  network.forEachLink([&](unsigned s, unsigned t, double w) {
    if (network.nodeId(s) == s11) out[network.nodeId(t)] = w;
  });

  // Home layer unchanged from spread; one diagonal inter link carrying the
  // spread per-layer aggregate.
  CHECK(out.size() == 2);
  CHECK(out.count(sid(1, 2)) == 1);
  CHECK(out.at(sid(1, 2)) == doctest::Approx(0.8875)); // home = spread: 0.15/4 + 0.85/1
  CHECK(out.count(sid(2, 1)) == 1);
  CHECK(out.at(sid(2, 1)) == doctest::Approx(0.1125)); // diagonal aggregate: 0.15 * 3/4
  // No inter links to neighbours in the target layer.
  CHECK(out.count(sid(2, 2)) == 0);
  CHECK(out.count(sid(2, 3)) == 0);
  CHECK(out.count(sid(2, 4)) == 0);
}

TEST_CASE("default simulated path still spreads to neighbours [fast][core][multilayer]")
{
  Network network(Config("--silent --directed", false));
  network.addMultilayerIntraLink(1, 1, 2, 1.0);
  network.addMultilayerIntraLink(1, 2, 1, 1.0);
  network.addMultilayerIntraLink(2, 1, 2, 1.0);
  network.addMultilayerIntraLink(2, 1, 3, 1.0);
  network.addMultilayerIntraLink(2, 1, 4, 1.0);

  network.postProcessInputData();

  auto sid = [&](unsigned layer, unsigned phys) { return network.layerNodes().at({ layer, phys }); };
  const unsigned s11 = sid(1, 1);

  std::map<unsigned int, double> out;
  network.forEachLink([&](unsigned s, unsigned t, double w) {
    if (network.nodeId(s) == s11) out[network.nodeId(t)] = w;
  });

  // Home intra link + three spread inter links to the target-layer neighbours.
  CHECK(out.size() == 4);
  CHECK(out.count(sid(2, 1)) == 0); // no diagonal coupling
  CHECK(out.count(sid(2, 2)) == 1);
  CHECK(out.count(sid(2, 3)) == 1);
  CHECK(out.count(sid(2, 4)) == 1);
}

TEST_CASE("multilayer-relax-to-self couples diagonal nodes in the explicit *Inter path [fast][core][multilayer]")
{
  Network network(Config("--silent --directed --multilayer-relax-to-self", false));
  // Intra
  network.addMultilayerIntraLink(1, 1, 2, 1.0);
  network.addMultilayerIntraLink(2, 1, 2, 1.0);
  network.addMultilayerIntraLink(2, 1, 3, 1.0);
  // Explicit inter link from (layer1, node1) to layer2
  network.addMultilayerInterLink({ 1, 1 }, 2, 0.5);

  network.postProcessInputData();

  auto sid = [&](unsigned layer, unsigned phys) { return network.layerNodes().at({ layer, phys }); };
  const unsigned s11 = sid(1, 1);

  std::map<unsigned int, double> out;
  network.forEachLink([&](unsigned s, unsigned t, double w) {
    if (network.nodeId(s) == s11) out[network.nodeId(t)] = w;
  });

  CHECK(out.count(sid(1, 2)) == 1); // intra, full weight
  CHECK(out.at(sid(1, 2)) == doctest::Approx(1.0));
  CHECK(out.count(sid(2, 1)) == 1); // single diagonal inter link
  CHECK(out.at(sid(2, 1)) == doctest::Approx(0.5)); // == interWeight
  CHECK(out.count(sid(2, 2)) == 0); // not spread to neighbours
  CHECK(out.count(sid(2, 3)) == 0);
}

TEST_CASE("explicit *Inter to-self link is dropped when the node is absent in the target layer (#1314) [fast][core][multilayer]")
{
  Network network(Config("--silent --directed --multilayer-relax-to-self", false));
  network.addMultilayerIntraLink(1, 1, 2, 1.0);
  // Layer 2 exists but node 1 has NO intra out-links there.
  network.addMultilayerIntraLink(2, 5, 6, 1.0);
  network.addMultilayerInterLink({ 1, 1 }, 2, 0.5);

  network.postProcessInputData();

  auto sid = [&](unsigned layer, unsigned phys) { return network.layerNodes().at({ layer, phys }); };
  const unsigned s11 = sid(1, 1);

  std::map<unsigned int, double> out;
  network.forEachLink([&](unsigned s, unsigned t, double w) {
    if (network.nodeId(s) == s11) out[network.nodeId(t)] = w;
  });

  // As in the default model: (2,1) has nowhere to relay the coupling's flow, so
  // the link is dropped instead of losing that flow.
  CHECK(network.layerNodes().find({ 2, 1 }) == nullptr);
  CHECK(out.size() == 1);
  CHECK(out.at(sid(1, 2)) == doctest::Approx(1.0));
}

TEST_CASE("multilayer-relax-to-self adds reverse diagonal inter link for undirected flow [fast][core][multilayer]")
{
  Network network(Config("--silent --multilayer-relax-to-self", false)); // undirected (default)
  network.addMultilayerIntraLink(1, 1, 2, 1.0);
  network.addMultilayerIntraLink(2, 1, 2, 1.0);
  network.addMultilayerInterLink({ 1, 1 }, 2, 0.5);

  network.postProcessInputData();

  auto sid = [&](unsigned layer, unsigned phys) { return network.layerNodes().at({ layer, phys }); };

  std::map<unsigned int, std::map<unsigned int, double>> out; // src -> (tgt -> w)
  network.forEachLink([&](unsigned s, unsigned t, double w) {
    out[network.nodeId(s)][network.nodeId(t)] = w;
  });

  // Forward and reverse diagonal coupling, both with interWeight.
  CHECK(out[sid(1, 1)].count(sid(2, 1)) == 1);
  CHECK(out[sid(1, 1)].at(sid(2, 1)) == doctest::Approx(0.5));
  CHECK(out[sid(2, 1)].count(sid(1, 1)) == 1);
  CHECK(out[sid(2, 1)].at(sid(1, 1)) == doctest::Approx(0.5));
  // Never spread to neighbours.
  CHECK(out[sid(1, 1)].count(sid(2, 2)) == 0);
}

namespace {

// The layer, node and state id of each node in a layer, in order.
std::vector<std::array<unsigned int, 3>> listLayerNodes(const Network& network)
{
  std::vector<std::array<unsigned int, 3>> nodes;
  network.layerNodes().forEach([&](infomap::LayerNode node, unsigned int stateId) { nodes.push_back({ { node.layer, node.node, stateId } }); });
  return nodes;
}

// Number of state links from each layer to each layer.
std::map<std::pair<unsigned int, unsigned int>, unsigned int> linksPerLayerPair(const Network& network)
{
  std::map<unsigned int, unsigned int> layerOf;
  network.layerNodes().forEach([&](infomap::LayerNode node, unsigned int stateId) { layerOf[stateId] = node.layer; });
  std::map<std::pair<unsigned int, unsigned int>, unsigned int> counts;
  network.forEachLink([&](unsigned int s, unsigned int t, double) {
    ++counts[{ layerOf.at(network.nodeId(s)), layerOf.at(network.nodeId(t)) }];
  });
  return counts;
}

// The same three nodes in layer 1 and a layer whose id is further away.
void addGappedLayers(Network& network, unsigned int topLayer = 7)
{
  for (unsigned int layer : { 1u, topLayer }) {
    network.addMultilayerIntraLink(layer, 1, 2, 1.0);
    network.addMultilayerIntraLink(layer, 2, 1, 1.0);
    network.addMultilayerIntraLink(layer, 2, 3, 1.0);
    network.addMultilayerIntraLink(layer, 3, layer == 1u ? 2u : 1u, 1.0);
  }
}

// The same directed triangle in every layer, so every pair of layers is equally
// similar and couples. A state links to its node's single out-neighbour in each
// layer within reach, three links for each pair of layers.
std::map<std::pair<unsigned int, unsigned int>, unsigned int> jsdLinksPerLayerPair(const std::string& flags, const std::vector<unsigned int>& layers)
{
  Network network(Config("--silent --directed --multilayer-relax-by-jsd " + flags, false));
  for (unsigned int layer : layers) {
    network.addMultilayerIntraLink(layer, 1, 2, 1.0);
    network.addMultilayerIntraLink(layer, 2, 3, 1.0);
    network.addMultilayerIntraLink(layer, 3, 1, 1.0);
  }
  network.postProcessInputData();
  return linksPerLayerPair(network);
}

// Three links for each pair (source layer, target layer) for which within holds.
template <typename Within>
std::map<std::pair<unsigned int, unsigned int>, unsigned int> expectedJsdLinks(const std::vector<unsigned int>& layers, Within within)
{
  std::map<std::pair<unsigned int, unsigned int>, unsigned int> counts;
  for (unsigned int a : layers) {
    for (unsigned int b : layers) {
      if (within(static_cast<int>(a), static_cast<int>(b))) {
        counts[{ a, b }] = 3;
      }
    }
  }
  return counts;
}

} // namespace

TEST_CASE("simulated relaxation without a limit couples layers with gapped ids [fast][core][multilayer]")
{
  // Layer ids 1 and 7 are further apart than the number of layers (#1322).
  // Each state links to the out-neighbours of its node in both layers:
  // node 1 has 1 + 1, node 2 has 2 + 2 and node 3 has 1 + 1 targets.
  Network network(Config("--silent --directed", false));
  addGappedLayers(network);
  network.postProcessInputData();

  using Counts = std::map<std::pair<unsigned int, unsigned int>, unsigned int>;
  CHECK(linksPerLayerPair(network) == Counts { { { 1, 1 }, 4 }, { { 1, 7 }, 4 }, { { 7, 1 }, 4 }, { { 7, 7 }, 4 } });

  // Further apart than the largest int
  const unsigned int farLayer = 2147483649u;
  Network farNetwork(Config("--silent --directed", false));
  addGappedLayers(farNetwork, farLayer);
  farNetwork.postProcessInputData();
  CHECK(linksPerLayerPair(farNetwork) == Counts { { { 1, 1 }, 4 }, { { 1, farLayer }, 4 }, { { farLayer, 1 }, 4 }, { { farLayer, farLayer }, 4 } });
}

TEST_CASE("a one-sided relax limit leaves the other direction unlimited across gapped ids [fast][core][multilayer]")
{
  using Counts = std::map<std::pair<unsigned int, unsigned int>, unsigned int>;
  SUBCASE("up 0")
  {
    Network network(Config("--silent --directed --multilayer-relax-limit-up 0", false));
    addGappedLayers(network);
    network.postProcessInputData();
    CHECK(linksPerLayerPair(network) == Counts { { { 1, 1 }, 4 }, { { 7, 1 }, 4 }, { { 7, 7 }, 4 } });
  }
  SUBCASE("down 0")
  {
    Network network(Config("--silent --directed --multilayer-relax-limit-down 0", false));
    addGappedLayers(network);
    network.postProcessInputData();
    CHECK(linksPerLayerPair(network) == Counts { { { 1, 1 }, 4 }, { { 1, 7 }, 4 }, { { 7, 7 }, 4 } });
  }
  SUBCASE("limit 5 is not enough")
  {
    Network network(Config("--silent --directed --multilayer-relax-limit 5", false));
    addGappedLayers(network);
    network.postProcessInputData();
    CHECK(linksPerLayerPair(network) == Counts { { { 1, 1 }, 4 }, { { 7, 7 }, 4 } });
  }
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
TEST_CASE("regularized relaxation couples layers with gapped ids [fast][core][multilayer]")
{
  // Every state links to its own node in every other layer, besides its
  // intra-layer out-links (#1322).
  Network network(Config("--silent --directed --regularized", false));
  addGappedLayers(network);
  network.postProcessInputData();

  using Counts = std::map<std::pair<unsigned int, unsigned int>, unsigned int>;
  CHECK(linksPerLayerPair(network) == Counts { { { 1, 1 }, 4 }, { { 1, 7 }, 3 }, { { 7, 1 }, 3 }, { { 7, 7 }, 4 } });
}
#endif

TEST_CASE("relax by JSD applies the relax limit in each direction [fast][core][multilayer]")
{
  // #1323: the limit reached limit layers down but limit - 1 up, and limit 0
  // dropped the intra-layer links too.
  const std::vector<unsigned int> layers { 1, 2, 3, 4 };
  for (int limit : { 0, 1, 2, 3 }) {
    CAPTURE(limit);
    CHECK(jsdLinksPerLayerPair("--multilayer-relax-limit " + std::to_string(limit), layers)
          == expectedJsdLinks(layers, [limit](int a, int b) { return std::abs(a - b) <= limit; }));
  }
  CHECK(jsdLinksPerLayerPair("", layers) == expectedJsdLinks(layers, [](int, int) { return true; }));
}

TEST_CASE("relax by JSD applies the one-sided relax limits [fast][core][multilayer]")
{
  // #1323: --multilayer-relax-limit-up and -down were ignored.
  const std::vector<unsigned int> layers { 1, 2, 3, 4 };
  CHECK(jsdLinksPerLayerPair("--multilayer-relax-limit-up 0", layers)
        == expectedJsdLinks(layers, [](int a, int b) { return b <= a; }));
  CHECK(jsdLinksPerLayerPair("--multilayer-relax-limit-down 0", layers)
        == expectedJsdLinks(layers, [](int a, int b) { return b >= a; }));
  CHECK(jsdLinksPerLayerPair("--multilayer-relax-limit-up 1 --multilayer-relax-limit-down 2", layers)
        == expectedJsdLinks(layers, [](int a, int b) { return b <= a ? a - b <= 2 : b - a <= 1; }));
  // The tighter of the symmetric and the one-sided limit applies.
  CHECK(jsdLinksPerLayerPair("--multilayer-relax-limit 1 --multilayer-relax-limit-down 0", layers)
        == expectedJsdLinks(layers, [](int a, int b) { return b >= a && b - a <= 1; }));
}

TEST_CASE("relax by JSD compares layer ids, gaps included [fast][core][multilayer]")
{
  const std::vector<unsigned int> layers { 1, 3, 7 };
  CHECK(jsdLinksPerLayerPair("", layers) == expectedJsdLinks(layers, [](int, int) { return true; }));
  CHECK(jsdLinksPerLayerPair("--multilayer-relax-limit 2", layers)
        == expectedJsdLinks(layers, [](int a, int b) { return std::abs(a - b) <= 2; }));
  // Further apart than the largest int
  const std::vector<unsigned int> farLayers { 1, 2147483649u };
  CHECK(jsdLinksPerLayerPair("", farLayers) == expectedJsdLinks(farLayers, [](int, int) { return true; }));
}

TEST_CASE("relax by JSD at relax rate 1 always leaves the layer [fast][core][multilayer]")
{
  // The weights divided by 1 - 1, and the run ended with a link weight of inf
  const std::vector<unsigned int> layers { 1, 2, 3 };
  CHECK(jsdLinksPerLayerPair("--multilayer-relax-rate 1", layers) == expectedJsdLinks(layers, [](int a, int b) { return a != b; }));
  // Without another layer to go to, the walker stays
  const std::vector<unsigned int> oneLayer { 1 };
  CHECK(jsdLinksPerLayerPair("--multilayer-relax-rate 1", oneLayer) == expectedJsdLinks(oneLayer, [](int, int) { return true; }));

  // A state node keeps its out-weight, and the network is the one that rates close to 1 approach
  const auto codelength = [](const std::string& relaxRate) {
    infomap::InfomapWrapper im("--silent --directed --to-nodes --no-infomap --multilayer-relax-by-jsd --multilayer-relax-rate " + relaxRate);
    im.addMultilayerIntraLink(1, 1, 2, 2.0);
    im.addMultilayerIntraLink(1, 1, 3, 1.0);
    im.addMultilayerIntraLink(1, 2, 1, 1.0);
    im.addMultilayerIntraLink(1, 3, 1, 3.0);
    im.addMultilayerIntraLink(2, 1, 2, 1.0);
    im.addMultilayerIntraLink(2, 2, 1, 1.0);
    im.addMultilayerIntraLink(2, 2, 3, 1.0);
    im.addMultilayerIntraLink(2, 3, 2, 1.0);
    im.addMultilayerIntraLink(3, 1, 2, 1.0);
    im.addMultilayerIntraLink(3, 2, 1, 4.0);
    im.run();
    return im.codelength();
  };
  CHECK(codelength("1") == doctest::Approx(codelength("0.99999999")).epsilon(1e-6));
}

namespace {

struct ListedLink {
  unsigned int source = 0;
  unsigned int target = 0;
  double weight = 0.0;

  bool operator==(const ListedLink& other) const
  {
    return source == other.source && target == other.target && weight == other.weight;
  }
};

// The links by state id, in the order forEachLink lists them.
std::vector<ListedLink> listLinks(const Network& network)
{
  std::vector<ListedLink> links;
  network.forEachLink([&](unsigned int s, unsigned int t, double weight) {
    links.push_back({ network.nodeId(s), network.nodeId(t), weight });
  });
  return links;
}

TEST_CASE("The links of a network keep their flow when the weights are released [fast][core][network]")
{
  infomap::InfomapWrapper im("--silent --two-level");
  im.addLink(0, 1, 2.0);
  im.addLink(1, 2, 1.0);
  im.addLink(2, 2, 1.0);
  im.run();

  Network& network = im.network();
  std::vector<ListedLink> before;
  const infomap::NetworkFlow& linkFlow = im.flow();
  linkFlow.forEachLinkFlow(network, [&](unsigned int s, unsigned int t, double flow) { before.push_back({ s, t, flow }); });
  network.releaseLinkWeights();
  std::vector<ListedLink> after;
  linkFlow.forEachLinkFlow(network, [&](unsigned int s, unsigned int t, double flow) { after.push_back({ s, t, flow }); });
  CHECK(after.size() == 3);
  CHECK(after == before);
  CHECK(network.numLinks() == 3);
  CHECK_THROWS_AS(listLinks(network), std::logic_error);
}

// Layers 1, 2 and 5 with different links and weights. Node 3 has no links in layer 5,
// node 4 has out-links in layer 5 only, node 6 has none at all, and node 2 has a
// self-link in layer 2 unless they are left out.
void addRelaxLayers(Network& network, bool withSelfLink = true)
{
  network.addMultilayerIntraLink(1, 1, 2, 1.0);
  network.addMultilayerIntraLink(1, 2, 3, 2.0);
  network.addMultilayerIntraLink(1, 3, 1, 0.5);
  network.addMultilayerIntraLink(1, 3, 4, 1.5);
  network.addMultilayerIntraLink(1, 3, 6, 0.25);
  network.addMultilayerIntraLink(2, 1, 3, 3.0);
  network.addMultilayerIntraLink(2, 2, 1, 1.0);
  if (withSelfLink) {
    network.addMultilayerIntraLink(2, 2, 2, 0.25);
  }
  network.addMultilayerIntraLink(2, 3, 4, 2.0);
  network.addMultilayerIntraLink(5, 1, 4, 1.0);
  network.addMultilayerIntraLink(5, 2, 1, 0.75);
  network.addMultilayerIntraLink(5, 4, 2, 1.25);
}

// A relax limit that reaches every layer changes no link, and takes the expansion to
// links of their own.
const std::string expandFlags = " --multilayer-relax-limit 10";

} // namespace

TEST_CASE("Simulated multilayer relaxation in factored form lists the links of the expansion [fast][core][multilayer]")
{
  for (const std::string flags : { "--directed", "--directed --multilayer-relax-rate 0.4", "--directed --multilayer-relax-rate 0", "--directed --multilayer-relax-rate 1", "" }) {
    CAPTURE(flags);
    Network factored(Config("--silent " + flags, false));
    addRelaxLayers(factored);
    factored.postProcessInputData();

    Network expanded(Config("--silent " + flags + expandFlags, false));
    addRelaxLayers(expanded);
    expanded.postProcessInputData();

    REQUIRE(factored.haveImplicitLinks());
    REQUIRE_FALSE(expanded.haveImplicitLinks());

    // The same state ids, and the same links with the same weights in the same order
    CHECK(listLayerNodes(factored) == listLayerNodes(expanded));
    CHECK(factored.numNodes() == expanded.numNodes());
    const auto links = listLinks(expanded);
    CHECK(listLinks(factored) == links);
    CHECK(factored.haveImplicitLinks()); // listing the links leaves the factored form

    CHECK(factored.numLinks() == links.size());
    CHECK(factored.numLinks() == expanded.numLinks());
    CHECK(factored.numSelfLinks() == expanded.numSelfLinks());
    CHECK(factored.sumLinkWeight() == doctest::Approx(expanded.sumLinkWeight()).epsilon(1e-14));
    CHECK(factored.sumSelfLinkWeight() == doctest::Approx(expanded.sumSelfLinkWeight()).epsilon(1e-14));
    CHECK(factored.sumWeightedDegree() == doctest::Approx(expanded.sumWeightedDegree()).epsilon(1e-14));
    for (unsigned int i = 0; i < expanded.numNodes(); ++i) {
      CAPTURE(i);
      CHECK(factored.nodeId(i) == expanded.nodeId(i));
      CHECK(factored.outDegree(i) == expanded.outDegree(i));
      CHECK(factored.isDangling(i) == expanded.isDangling(i));
    }
    CHECK(factored.outWeights() == expanded.outWeights());

    // As links of their own they are the same links still
    factored.materializeImplicitLinks();
    CHECK_FALSE(factored.haveImplicitLinks());
    CHECK(listLinks(factored) == links);
    CHECK(factored.numLinks() == links.size());
  }
}

TEST_CASE("The intra-layer links to a node are kept once in an undirected network [fast][core][multilayer]")
{
  struct Case {
    std::string flags;
    double weightBack;
    bool isSymmetric;
  };
  // Links of a directed network are the same both ways if they are entered so
  for (const Case& c : { Case { "", 1.0, true }, Case { "--directed", 1.0, true }, Case { "--directed", 2.0, false }, Case { "--directed", 0.0, false } }) {
    CAPTURE(c.flags);
    CAPTURE(c.weightBack);
    Network network(Config("--silent " + c.flags, false));
    std::vector<std::array<unsigned int, 3>> entered { { { 1, 1, 2 } }, { { 1, 2, 3 } }, { { 2, 3, 1 } }, { { 2, 4, 1 } } };
    for (const auto& link : entered) {
      network.addMultilayerIntraLink(link[0], link[1], link[2], 1.0);
      if (c.weightBack > 0.0 && !c.flags.empty())
        network.addMultilayerIntraLink(link[0], link[2], link[1], c.weightBack);
    }
    network.postProcessInputData();
    network.finalizeLinks();
    REQUIRE(network.haveImplicitLinks());
    const auto& links = network.implicitLinks();
    CHECK(links.isSymmetric == c.isSymmetric);
    CHECK(links.inSources.empty() == c.isSymmetric);

    using Listed = std::vector<std::tuple<unsigned int, unsigned int, double>>; // Source, target and weight
    Listed fromSources;
    Listed toTargets;
    for (unsigned int node = 0; node < links.numNodes(); ++node) {
      for (unsigned int e = links.offsets[node]; e < links.offsets[node + 1]; ++e)
        fromSources.emplace_back(node, links.targets[e], links.weights[e]);
      for (unsigned int e = links.offsetsTo()[node]; e < links.offsetsTo()[node + 1]; ++e)
        toTargets.emplace_back(links.sourcesTo()[e], node, links.weightsTo()[e]);
    }
    std::sort(toTargets.begin(), toTargets.end());
    CHECK(fromSources == toTargets);
  }
}

TEST_CASE("Simulated multilayer relaxation stores the intra-layer links only [fast][core][multilayer]")
{
  Network network(Config("--silent --directed", false));
  addRelaxLayers(network);
  network.postProcessInputData();
  network.finalizeLinks();

  REQUIRE(network.haveImplicitLinks());
  const auto& links = network.implicitLinks();
  CHECK(links.targets.size() == 12); // the links entered
  CHECK(links.numLinks == network.numLinks());
  CHECK(links.numLinks > links.targets.size());
  CHECK(links.numNodes() == network.numNodes());

  // One group for each physical node, with its state node in each layer
  const auto& stateIds = network.layerNodes();
  std::map<unsigned int, unsigned int> indexOfId;
  for (unsigned int i = 0; i < network.numNodes(); ++i) {
    indexOfId[network.nodeId(i)] = i;
  }
  CHECK(links.numGroups() == 5);
  const unsigned int node2InLayer1 = indexOfId.at(stateIds.at({ 1, 2 }));
  const unsigned int group = links.groupOfNode[node2InLayer1];
  CHECK(links.groupOffsets[group + 1] - links.groupOffsets[group] == 3);
  for (unsigned int layer : { 2u, 5u }) {
    CHECK(links.groupOfNode[indexOfId.at(stateIds.at({ layer, 2 }))] == group);
  }
  // Node 2 has out-weight 2 in layer 1 and 2 + 1.25 + 0.75 in all layers
  CHECK(links.relaxScale[node2InLayer1] == doctest::Approx(0.15 / 4.0));
  CHECK(links.intraScale[node2InLayer1] == doctest::Approx(0.85 / 2.0));
  CHECK(network.outDegree(node2InLayer1) == 4);
}

TEST_CASE("The summed weights of the factored form are those of the links it lists [fast][core][multilayer]")
{
  for (const std::string flags : { "--directed", "--directed --multilayer-relax-rate 0.4", "--directed --multilayer-relax-rate 0", "--directed --multilayer-relax-rate 1", "" }) {
    CAPTURE(flags);
    Network network(Config("--silent " + flags, false));
    addRelaxLayers(network);
    network.postProcessInputData();
    REQUIRE(network.haveImplicitLinks());

    std::vector<double> outWeight(network.numNodes(), 0.0);
    std::vector<double> selfLinkWeight(network.numNodes(), 0.0);
    network.forEachLink([&](unsigned int s, unsigned int t, double weight) {
      outWeight[s] += weight;
      if (s == t) {
        selfLinkWeight[s] += weight;
      }
    });

    // The flow and the network's totals take the same sum per state node, so the
    // totals are those sums added up, to the last bit
    const auto& links = network.implicitLinks();
    double sumLinkWeight = 0.0;
    double sumSelfLinkWeight = 0.0;
    for (unsigned int s = 0; s < network.numNodes(); ++s) {
      CAPTURE(s);
      CHECK(links.outWeight(s) == doctest::Approx(outWeight[s]).epsilon(1e-14));
      CHECK(links.selfLinkWeight(s) == selfLinkWeight[s]);
      sumLinkWeight += links.outWeight(s);
      sumSelfLinkWeight += links.selfLinkWeight(s);
    }
    CHECK(sumLinkWeight > 0.0);
    CHECK(network.sumLinkWeight() == sumLinkWeight);
    CHECK(network.sumSelfLinkWeight() == sumSelfLinkWeight);
  }
}

TEST_CASE("A node added to links in factored form leaves the same links, as links of their own [fast][core][multilayer]")
{
  // Matchable ids leave gaps between the state ids, so a new node can come before the others
  for (const std::string flags : { "", " --matchable-multilayer-ids 8" }) {
    CAPTURE(flags);
    Network network(Config("--silent --directed" + flags, false));
    addRelaxLayers(network);
    network.postProcessInputData();
    REQUIRE(network.haveImplicitLinks());
    const auto links = listLinks(network);
    const unsigned int numNodes = network.numNodes();
    const unsigned int firstId = network.nodes().begin()->first;
    const unsigned int lastId = network.nodes().maxId();
    REQUIRE((firstId > 0) == !flags.empty());

    // A node that is there already moves no index
    network.addNode(lastId);
    CHECK(network.haveImplicitLinks());

    for (const unsigned int newId : { firstId > 0 ? firstId - 1 : lastId + 1, lastId + 2 }) {
      CAPTURE(newId);
      network.addNode(newId);
      CHECK_FALSE(network.haveImplicitLinks());
      CHECK(listLinks(network) == links);
      CHECK(network.outDegree(network.indexOfId(newId)) == 0);
    }
    CHECK(network.numNodes() == numNodes + 2);
    CHECK(network.numLinks() == links.size());
  }
}

TEST_CASE("A node added to links in factored form is returned as the one in the network [fast][core][multilayer]")
{
  Network network(Config("--silent --directed", false));
  addRelaxLayers(network);
  network.postProcessInputData();
  REQUIRE(network.haveImplicitLinks());

  const unsigned int newId = network.nodes().maxId() + 1;
  const auto added = network.addNode(newId, 3.5);
  CHECK(added.second);
  CHECK(added.first->first == newId);
  CHECK(&added.first->second == &network.nodes().find(newId)->second);
  CHECK(network.nodes().find(newId)->second.weight == 3.5);
}

TEST_CASE("A node added after the links are built leaves the links between the nodes they join [fast][core]")
{
  for (const bool aggregatedInMap : { false, true }) {
    CAPTURE(aggregatedInMap);
    Network network(Config("--silent --directed", false));
    network.addLink(1, 2, 1.0);
    network.addLink(2, 3, 2.0);
    network.addLink(3, 1, 0.5);
    network.addLink(3, 4, 1.5);
    network.addLink(4, 5, 0.25);
    if (aggregatedInMap) {
      // Removing a link moves the links to the map that the multilayer expansion builds in
      network.addLink(5, 1, 1.0);
      REQUIRE(network.removeLink(5, 1));
    }
    const auto links = listLinks(network); // builds the links
    REQUIRE(links.size() == 5);

    // Before and after the other nodes
    for (const unsigned int newId : { 0u, 9u }) {
      CAPTURE(newId);
      network.addNode(newId);
      CHECK(listLinks(network) == links);
      CHECK(network.outDegree(network.indexOfId(newId)) == 0);
    }
    CHECK(network.numNodes() == 7);
    CHECK(network.numLinks() == links.size());
  }
}

TEST_CASE("Multilayer input the factored form does not cover is expanded to links of its own [fast][core][multilayer]")
{
  const auto haveImplicitLinks = [](const std::string& flags, bool withSelfLink = true) {
    Network network(Config("--silent --directed " + flags, false));
    addRelaxLayers(network, withSelfLink);
    network.postProcessInputData();
    return network.haveImplicitLinks();
  };

  CHECK(haveImplicitLinks(""));
  CHECK_FALSE(haveImplicitLinks("--multilayer-relax-limit 1"));
  CHECK_FALSE(haveImplicitLinks("--multilayer-relax-limit-up 0"));
  CHECK_FALSE(haveImplicitLinks("--multilayer-relax-limit-down 0"));
  CHECK_FALSE(haveImplicitLinks("--multilayer-relax-to-self"));
  CHECK_FALSE(haveImplicitLinks("--multilayer-relax-by-jsd"));
  CHECK_FALSE(haveImplicitLinks("--weight-threshold 0.1"));
  // Without self-links the state node of a self-link loses that link but keeps the links
  // to the other layers
  CHECK_FALSE(haveImplicitLinks("--no-self-links"));
  CHECK(haveImplicitLinks("--no-self-links", false));

  SUBCASE("explicit inter-layer links")
  {
    Network network(Config("--silent --directed", false));
    addRelaxLayers(network);
    network.addMultilayerInterLink({ 1, 1 }, 2, 0.5);
    network.postProcessInputData();
    CHECK_FALSE(network.haveImplicitLinks());
  }
  SUBCASE("a link weight the expansion drops")
  {
    Network network(Config("--silent --directed", false));
    addRelaxLayers(network);
    network.addMultilayerIntraLink(5, 2, 4, 1e-15); // relaxed to from layer 1: 0.15 / 4 * 1e-15 < 1e-16
    network.postProcessInputData();
    CHECK_FALSE(network.haveImplicitLinks());

    Network expanded(Config("--silent --directed" + expandFlags, false));
    addRelaxLayers(expanded);
    expanded.addMultilayerIntraLink(5, 2, 4, 1e-15);
    expanded.postProcessInputData();
    CHECK(listLinks(network) == listLinks(expanded));
  }
}

TEST_CASE("Adding a link to a network in factored form keeps the links it stands for [fast][core][multilayer]")
{
  Network network(Config("--silent --directed", false));
  addRelaxLayers(network);
  network.postProcessInputData();
  REQUIRE(network.haveImplicitLinks());
  auto links = listLinks(network);
  const unsigned int numLinks = network.numLinks();

  const auto& stateIds = network.layerNodes();
  const unsigned int source = stateIds.at({ 5, 4 });
  const unsigned int target = stateIds.at({ 1, 6 });
  network.addLink(source, target, 2.5);

  CHECK_FALSE(network.haveImplicitLinks());
  CHECK(network.numLinks() == numLinks + 1);
  const auto withAdded = listLinks(network);
  REQUIRE(withAdded.size() == links.size() + 1);
  const ListedLink added { source, target, 2.5 };
  CHECK(std::count(withAdded.begin(), withAdded.end(), added) == 1);
  for (const auto& link : links) {
    CHECK(std::count(withAdded.begin(), withAdded.end(), link) == 1);
  }

  SUBCASE("clearing the links clears the factored form")
  {
    Network cleared(Config("--silent --directed", false));
    addRelaxLayers(cleared);
    cleared.postProcessInputData();
    REQUIRE(cleared.haveImplicitLinks());
    cleared.clearLinks();
    CHECK_FALSE(cleared.haveImplicitLinks());
    CHECK(listLinks(cleared).empty());
  }
}

TEST_CASE("NetworkBuilder validates bipartite intake while building Network state [fast][core][parser]")
{
  const std::string path = "invalid_bipartite_test.net";
  {
    std::ofstream out(path.c_str());
    out << "*Bipartite 4\n";
    out << "1 2 1\n";
  }

  Config config;
  config.silent = true;
  Network network(config);

  CHECK_THROWS_WITH_AS(
      network.readInputData(path),
      "Bipartite link '1 2 1' must cross bipartite start id 4.",
      std::runtime_error);

  std::remove(path.c_str());
}

TEST_CASE("NetworkBuilder owns metadata and multilayer intake summaries [fast][core][parser]")
{
  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/intra_inter.net"));
  CHECK(network.haveMemoryInput());
  CHECK(network.isMultilayerNetwork());

  network.readMetaData(infomap::test::repoPath("test/fixtures/meta/states.meta"));
  CHECK(network.numMetaDataColumns() == 1);
  CHECK(network.metaData().size() == 6);
}

TEST_CASE("NetworkBuilder accumulate=false replaces previous intake state [fast][core][parser]")
{
  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/accumulate_a.net"));
  CHECK(network.nodes().count(1) == 1);
  network.readInputData(infomap::test::repoPath("test/fixtures/networks/accumulate_b.net"), false);

  CHECK(network.nodes().count(1) == 0);
  CHECK(network.nodes().count(3) == 1);
}

TEST_CASE("NetworkInputParser emits events for link-list input [fast][core][parser]")
{
  FakeInputSink sink;

  parseNetworkFile(infomap::test::repoPath("test/fixtures/graphs/twotriangles_unweighted.edges"), sink, defaultInputOptions);

  CHECK(sink.links.size() == 7);
  CHECK(sink.links.front().source == 1);
  CHECK(sink.links.front().target == 2);
  CHECK(sink.links.front().weight == doctest::Approx(1.0));
}

TEST_CASE("NetworkInputParser accepts explicit parser options without querying sink state [fast][core][parser]")
{
  FakeInputSink sink;
  const infomap::input::NetworkInputOptions options { false, 3 };

  parseNetworkFile(infomap::test::repoPath("examples/networks/multilayer.net"), sink, options);

  CHECK(sink.multilayerLinks.size() == 16);
  CHECK(sink.matchableIds == 0);
}

TEST_CASE("NetworkInputParser emits vertex and bipartite events [fast][core][parser]")
{
  FakeInputSink sink;

  parseNetworkFile(infomap::test::repoPath("examples/networks/bipartite.net"), sink, defaultInputOptions);

  CHECK(sink.vertices.size() == 5);
  CHECK(sink.vertices.front().id == 1);
  CHECK(sink.vertices.front().name == "Node 1");
  CHECK(sink.bipartiteStartId == 4);
  CHECK(sink.bipartiteLinks.size() == 4);
}

TEST_CASE("NetworkInputParser emits state-network events [fast][core][parser]")
{
  FakeInputSink sink;

  parseNetworkFile(infomap::test::repoPath("examples/networks/states.net"), sink, defaultInputOptions);

  CHECK(sink.vertices.size() == 5);
  CHECK(sink.stateNodes.size() == 6);
  CHECK(sink.stateNodes.front().node.id == 1);
  CHECK(sink.stateNodes.front().node.physicalId == 1);
  CHECK(sink.links.size() == 16);
}

TEST_CASE("NetworkInputParser emits explicit multilayer events [fast][core][parser]")
{
  FakeInputSink sink;

  parseNetworkFile(infomap::test::repoPath("examples/networks/multilayer.net"), sink, defaultInputOptions);

  CHECK(sink.vertices.size() == 5);
  CHECK(sink.multilayerLinks.size() == 16);
  CHECK(sink.numIntraLayerLinks() == 12);
  CHECK(sink.numInterLayerLinks() == 4);
}

TEST_CASE("NetworkInputParser emits intra and inter events [fast][core][parser]")
{
  FakeInputSink sink;

  parseNetworkFile(infomap::test::repoPath("test/fixtures/networks/intra_inter.net"), sink, defaultInputOptions);

  CHECK(sink.intraLinks.size() == 2);
  CHECK(sink.interLinks.size() == 2);
  CHECK(sink.intraLinks.front().layer == 1);
  CHECK(sink.interLinks.front().sourceLayer == 1);
  CHECK(sink.interLinks.front().targetLayer == 2);
}

TEST_CASE("NetworkInputParser emits metadata events [fast][core][parser]")
{
  FakeInputSink sink;

  parseMetaDataFile(infomap::test::repoPath("test/fixtures/meta/states.meta"), sink);

  CHECK(sink.metaDataRows.size() == 6);
  CHECK(sink.metaDataRows.front().size() == 1);
}

TEST_CASE("The line endings of a file do not change its lines [fast][core][parser]")
{
  // Longer than the 64 KiB that are read at a time, with the line endings moved one
  // byte at a time across the border between two chunks.
  const auto readBack = [](const std::string& bytes, unsigned long long& size) {
    const auto path = infomap::test::tempFilePath("infomap_line_endings.net");
    {
      std::ofstream out(path, std::ios::binary);
      out << bytes;
    }
    std::string text;
    {
      infomap::InputFile file(path);
      std::ostringstream content;
      content << file.stream().rdbuf();
      text = content.str();
      size = file.identity().size;
    }
    std::remove(path.c_str());
    return text;
  };

  for (std::size_t shift = 0; shift < 5; ++shift) {
    std::string expected = "#" + std::string(shift, 'x') + "\n\n";
    while (expected.size() < 140000)
      expected += "10 2\n";
    for (const std::string ending : { "\n", "\r\n", "\r" }) {
      CAPTURE(shift);
      CAPTURE(ending.size());
      std::string bytes;
      for (const char c : expected) {
        if (c == '\n')
          bytes += ending;
        else
          bytes += c;
      }
      unsigned long long size = 0;
      const bool same = readBack(bytes, size) == expected;
      CHECK(same);
      CHECK(size == bytes.size());
    }
  }

  unsigned long long size = 0;
  CHECK(readBack("1 2\r\r\n2 3\r3 1\n\r4 1", size) == "1 2\n\n2 3\n3 1\n\n4 1");
  CHECK(readBack("\r", size) == "\n");
}

// A blank line holds a "\r" in a CRLF file if nothing translates it, and a line of
// spaces or a tab is just as blank.
TEST_CASE("NetworkInputParser skips whitespace-only lines, also with CRLF line endings [fast][core][parser]")
{
  const auto network = infomap::test::tempFilePath("infomap_blank_lines.net");
  const auto states = infomap::test::tempFilePath("infomap_blank_lines_states.net");
  const auto meta = infomap::test::tempFilePath("infomap_blank_lines.meta");
  {
    std::ofstream out(network, std::ios::binary);
    out << "*Vertices 3\r\n1 \"a\"\r\n\r\n2 \"b\"\r\n  \r\n3 \"c\"\r\n\r\n"
        << "*Edges\r\n1 2\r\n\r\n2 3 0.5\r\n\t\r\n3 1\r\n\r\n";
  }
  {
    std::ofstream out(states, std::ios::binary);
    out << "*States\r\n1 1\r\n\r\n2 2\r\n \r\n*Links\r\n1 2\r\n\r\n2 1\r\n";
  }
  {
    std::ofstream out(meta, std::ios::binary);
    out << "1 1\r\n\r\n2 2\r\n \r\n";
  }

  FakeInputSink sink;
  parseNetworkFile(network, sink, defaultInputOptions);
  CHECK(sink.vertices.size() == 3);
  CHECK(sink.vertices.back().name == "c");
  REQUIRE(sink.links.size() == 3);
  CHECK(sink.links[1].weight == doctest::Approx(0.5));

  FakeInputSink stateSink;
  parseNetworkFile(states, stateSink, defaultInputOptions);
  CHECK(stateSink.stateNodes.size() == 2);
  CHECK(stateSink.links.size() == 2);

  FakeInputSink metaSink;
  parseMetaDataFile(meta, metaSink);
  CHECK(metaSink.metaDataRows.size() == 2);

  std::remove(network.c_str());
  std::remove(states.c_str());
  std::remove(meta.c_str());
}

// The three ways a link list most often is not one: a header row, comma
// separators, and node names where ids belong. The refusal used to quote the line
// and stop there, leaving the reader to guess what a link line looks like.
TEST_CASE("NetworkInputParser says what a link line must look like [fast][core][parser]")
{
  const std::string expected = ": expected 'source target [weight]' with non-negative integer node ids separated by whitespace. Header rows, comma separators and node names are not supported.";

  for (const std::string line : { "source target weight", "1,2,3.5", "OSL ARN 12", "1 two" }) {
    const auto path = infomap::test::tempFilePath("infomap_bad_link_line.net");
    {
      std::ofstream out(path, std::ios::binary);
      out << "# a comment is fine\n1 2 0.5\n"
          << line << "\n";
    }

    FakeInputSink sink;
    CHECK_THROWS_WITH_AS(
        parseNetworkFile(path, sink, defaultInputOptions),
        ("Can't parse link data from line '" + line + "'" + expected).c_str(),
        std::runtime_error);
    std::remove(path.c_str());
  }
}

TEST_CASE("NetworkInputParser preserves malformed multilayer errors [fast][core][parser]")
{
  FakeInputSink sink;

  CHECK_THROWS_WITH_AS(
      parseNetworkFile(infomap::test::repoPath("test/fixtures/networks/invalid_multilayer.net"), sink, defaultInputOptions),
      "Can't parse multilayer link data from line '1 1 broken'",
      std::runtime_error);
}

TEST_CASE("StateNetwork builds CSR link storage after finalize [fast][core][csr]")
{
  Network network(Config{});
  network.addLink(1, 2, 1.0);
  network.addLink(1, 3, 2.0);
  network.addLink(2, 3, 4.0);
  network.finalizeLinks();

  CHECK(network.numNodes() == 3);
  CHECK(network.numLinks() == 3);
  CHECK(network.outDegree(network.indexOfId(1)) == 2); // node 1 -> {2,3}
  CHECK(network.outDegree(network.indexOfId(2)) == 1); // node 2 -> {3}
  CHECK(network.isDangling(network.indexOfId(3)));      // node 3 has no out-links
  CHECK(network.nodeId(0) == 1);                         // sorted ids {1,2,3}

  std::vector<std::tuple<unsigned int, unsigned int, double>> seen;
  network.forEachLink([&](unsigned int s, unsigned int t, double w) {
    seen.emplace_back(network.nodeId(s), network.nodeId(t), w);
  });
  REQUIRE(seen.size() == 3);
  CHECK(std::get<0>(seen[0]) == 1);
  CHECK(std::get<1>(seen[0]) == 2);
  CHECK(std::get<2>(seen[2]) == doctest::Approx(4.0));
}

TEST_CASE("CSR build matches a map reference with dense, sparse and huge ids [fast][core][csr]")
{
  // addLink remembers seen ids in a bitmap that only covers ids up to a bound, and
  // finalize maps ids to indices through a table only when they are dense enough.
  // Mix ids on both sides of each bound, and repeat links in a scrambled order, so
  // that every path and the arrival-order weight merge are exercised.
  for (const unsigned int scale : { 1u, 1000u, 4000000u }) {
    Network network(Config {});
    std::map<std::pair<unsigned int, unsigned int>, double> reference;
    std::map<unsigned int, bool> ids;
    const auto idOf = [scale](unsigned int x) { return x % 3 == 0 ? x * scale : x; };
    unsigned int state = 12345;
    for (int i = 0; i < 2000; ++i) {
      state = state * 1103515245u + 12345u;
      const unsigned int a = idOf((state >> 8) % 97);
      state = state * 1103515245u + 12345u;
      const unsigned int b = idOf((state >> 8) % 97);
      const double w = 0.1 * static_cast<double>(1 + (state >> 20) % 7);
      network.addLink(a, b, w);
      reference[std::make_pair(a, b)] += w;
      ids[a] = ids[b] = true;
    }
    network.finalizeLinks();

    CHECK(network.numNodes() == ids.size());
    CHECK(network.numLinks() == reference.size());
    std::map<std::pair<unsigned int, unsigned int>, double> seen;
    network.forEachLink([&](unsigned int s, unsigned int t, double w) {
      seen[std::make_pair(network.nodeId(s), network.nodeId(t))] = w;
    });
    CHECK(seen == reference); // exact: duplicates are summed in arrival order

    // clear() forgets the seen ids along with the nodes.
    network.clear();
    network.addLink(idOf(3), idOf(1), 1.0);
    network.finalizeLinks();
    CHECK(network.numNodes() == 2);
    CHECK(network.numLinks() == 1);
    CHECK(network.nodeId(0) == 1);
    CHECK(network.nodeId(1) == idOf(3));
  }
}

TEST_CASE("looksLikeJsonNetwork detects JSON by content [fast][core][parser][json]")
{
  {
    infomap::InputFile file(infomap::test::repoPath("test/fixtures/networks/json/standard_minimal.json"));
    CHECK(infomap::input::looksLikeJsonNetwork(file));
  }
  {
    infomap::InputFile file(infomap::test::repoPath("test/fixtures/networks/states.net"));
    CHECK_FALSE(infomap::input::looksLikeJsonNetwork(file));
  }
}

TEST_CASE("JSON parser emits link events for a standard network [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/standard_minimal.json"), sink, defaultInputOptions);

  CHECK(sink.vertices.empty());
  CHECK(sink.links.size() == 3);
  CHECK(sink.links.front().source == 1);
  CHECK(sink.links.front().target == 2);
  CHECK(sink.links.front().weight == doctest::Approx(1.0));
}

TEST_CASE("JSON parser emits vertex events with names and weights [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/standard.json"), sink, defaultInputOptions);

  CHECK(sink.vertices.size() == 2);
  CHECK(sink.vertices.front().id == 1);
  CHECK(sink.vertices.front().name == "Species A");
  CHECK(sink.vertices.front().hasWeight);
  CHECK(sink.vertices.front().weight == doctest::Approx(2.0));
  CHECK(sink.vertices.back().id == 2);
  CHECK_FALSE(sink.vertices.back().hasWeight);
  CHECK(sink.links.size() == 1);
}

TEST_CASE("JSON parser is emitter-independent (edges before discriminators) [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/standard_keys_sorted.json"), sink, defaultInputOptions);

  CHECK(sink.links.size() == 1);
  CHECK(sink.links.front().source == 1);
  CHECK(sink.links.front().target == 2);
}

TEST_CASE("JSON fields after an array are found whatever the array holds [fast][core][parser][json]")
{
  const std::string path = "json_fields_after_array_test.json";
  // Long enough that the array is read in several pieces.
  std::string nodes;
  for (unsigned int id = 1; id <= 5000; ++id)
    nodes += (id > 1 ? "," : "") + std::string(R"({"id":)") + std::to_string(id) + R"(,"name":"]}\"[{\\"})";
  std::ofstream(path) << R"({"nodes":[)" << nodes << R"(],"edges":[{"source":1,"target":4001}],)"
                      << R"("bipartiteStartId":4001,"type":"bipartite","version":"1.0","format":"infomap-network"})";

  FakeInputSink sink;
  parseJsonNetworkFile(path, sink, defaultInputOptions);
  std::remove(path.c_str());

  REQUIRE(sink.vertices.size() == 5000);
  CHECK(sink.vertices.back().name == "]}\"[{\\");
  CHECK(sink.bipartiteStartId == 4001);
  CHECK(sink.bipartiteLinks.size() == 1);
}

TEST_CASE("A JSON syntax error is refused with its position [fast][core][parser][json]")
{
  const std::string path = "json_syntax_error_test.json";
  const std::string header = R"({"format":"infomap-network","version":"1.0","edges":[{"source":1,"target":2})";
  std::string rest;
  SUBCASE("inside an array") { rest = R"( {"source":2,"target":3}]})"; }
  SUBCASE("at the root") { rest = R"(] {})"; }
  SUBCASE("cut short in a string") { rest = R"(,{"sour)"; }
  std::ofstream(path) << header << rest;

  FakeInputSink sink;
  std::string message;
  try {
    parseJsonNetworkFile(path, sink, defaultInputOptions);
  } catch (const std::runtime_error& error) {
    message = error.what();
  }
  std::remove(path.c_str());

  CAPTURE(message);
  const std::string start = "JSON parse error at byte ";
  REQUIRE(message.compare(0, start.size(), start) == 0);
  CHECK(std::stoul(message.substr(start.size())) > header.size());
}

TEST_CASE("A JSON syntax error is reported rather than a fault it hides or follows [fast][core][parser][json]")
{
  std::string document;
  std::size_t faultPosition = 0;
  const std::string start = R"({"format":"infomap-network","version":"1.0",)";
  SUBCASE("mismatched brackets that hide the edges")
  {
    document = start + R"("nodes":[{"id":1,{"id":2}],"edges":[{"source":1,"target":2}}]})";
    faultPosition = document.find(R"({"id":2})");
  }
  SUBCASE("an unknown version before it")
  {
    document = R"({"format":"infomap-network","version":"9.0","edges":[{"source":1 "target":2}]})";
    faultPosition = document.find(R"("target")");
  }
  SUBCASE("a link without a target before it")
  {
    document = start + R"("edges":[{"source":1},{"source":1 "target":2}]})";
    faultPosition = document.find(R"("target")");
  }
  const std::string path = "json_syntax_error_first_test.json";
  std::ofstream(path) << document;

  FakeInputSink sink;
  std::string message;
  try {
    parseJsonNetworkFile(path, sink, defaultInputOptions);
  } catch (const std::runtime_error& error) {
    message = error.what();
  }
  std::remove(path.c_str());

  CAPTURE(message);
  const std::string prefix = "JSON parse error at byte ";
  REQUIRE(message.compare(0, prefix.size(), prefix) == 0);
  CHECK(std::stoul(message.substr(prefix.size())) > faultPosition);
}

TEST_CASE("JSON parser accepts integral-valued doubles as ids [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/coercion_integral_double.json"), sink, defaultInputOptions);

  CHECK(sink.vertices.size() == 1);
  CHECK(sink.vertices.front().id == 10);
  CHECK(sink.links.size() == 1);
  CHECK(sink.links.front().source == 10);
  CHECK(sink.links.front().target == 11);
}

TEST_CASE("JSON parser rejects non-integral ids [fast][core][parser][json]")
{
  FakeInputSink sink;

  CHECK_THROWS_AS(
      parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/invalid/noninteger_id.json"), sink, defaultInputOptions),
      std::runtime_error);
}

TEST_CASE("Network builds a standard network from JSON via format detection [fast][core][parser][json]")
{
  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/json/standard_minimal.json"));

  CHECK_FALSE(network.haveMemoryInput());
  CHECK(network.numNodes() == 3);
  CHECK(network.numLinks() == 3);
}

TEST_CASE("JSON parser tolerates unknown fields [fast][core][parser][json]")
{
  const std::string path = "json_unknown_field_test.json";
  {
    std::ofstream out(path.c_str());
    out << R"({"format":"infomap-network","version":"1.0",)"
        << R"("description":"a comment","customRootAttr":42,)"
        << R"("edges":[{"source":1,"target":2,"wieght":5.0}]})";
  }

  FakeInputSink sink;
  parseJsonNetworkFile(path, sink, defaultInputOptions);

  CHECK(sink.links.size() == 1);
  CHECK(sink.links.front().weight == doctest::Approx(1.0)); // typo'd weight ignored, default used

  std::remove(path.c_str());
}

TEST_CASE("JSON parser emits bipartite events [fast][core][parser][json]")
{
  FakeInputSink sink;
  sink.onBipartiteStart(0);

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/bipartite.json"), sink, defaultInputOptions);

  CHECK(sink.bipartiteStartId == 4);
  CHECK(sink.bipartiteLinks.size() == 1);
  CHECK(sink.bipartiteLinks.front().source == 1);
  CHECK(sink.bipartiteLinks.front().target == 4);
  CHECK(sink.vertices.size() == 2);
}

TEST_CASE("JSON parser rejects bipartite without start id [fast][core][parser][json]")
{
  FakeInputSink sink;

  CHECK_THROWS_AS(
      parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/invalid/bipartite_no_start.json"), sink, defaultInputOptions),
      std::runtime_error);
}

TEST_CASE("JSON parser emits explicit state events [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/state.json"), sink, defaultInputOptions);

  CHECK(sink.vertices.size() == 2);
  CHECK(sink.stateNodes.size() == 2);
  CHECK(sink.stateNodes.front().node.id == 1);
  CHECK(sink.stateNodes.front().node.physicalId == 1);
  CHECK(sink.stateNodes.front().hasWeight);
  CHECK(sink.stateNodes.front().node.weight == doctest::Approx(0.4));
  CHECK(sink.links.size() == 1);
}

TEST_CASE("JSON parser infers identity states when states[] omitted [fast][core][parser][json]")
{
  const std::string path = "json_state_inferred_test.json";
  {
    std::ofstream out(path.c_str());
    out << R"({"format":"infomap-network","version":"1.0","type":"state",)"
        << R"("edges":[{"source":1,"target":2},{"source":2,"target":3}]})";
  }

  FakeInputSink sink;
  parseJsonNetworkFile(path, sink, defaultInputOptions);

  CHECK(sink.stateNodes.size() == 3); // 1, 2, 3 inferred once each
  CHECK(sink.stateNodes.front().node.id == sink.stateNodes.front().node.physicalId);
  CHECK(sink.links.size() == 2);

  std::remove(path.c_str());
}

TEST_CASE("JSON parser emits full multilayer events [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/multilayer_full.json"), sink, defaultInputOptions);

  REQUIRE(sink.multilayerLinks.size() == 1);
  CHECK(sink.multilayerLinks.front().sourceLayer == 1);
  CHECK(sink.multilayerLinks.front().sourceNode == 1);
  CHECK(sink.multilayerLinks.front().targetLayer == 2);
  CHECK(sink.multilayerLinks.front().targetNode == 2);
}

TEST_CASE("JSON parser emits intra-layer multilayer events [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/multilayer_intra.json"), sink, defaultInputOptions);

  REQUIRE(sink.intraLinks.size() == 1);
  CHECK(sink.intraLinks.front().layer == 1);
  CHECK(sink.intraLinks.front().sourceNode == 1);
  CHECK(sink.intraLinks.front().targetNode == 2);
}

TEST_CASE("JSON parser emits intra-inter multilayer events [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/multilayer_intra_inter.json"), sink, defaultInputOptions);

  REQUIRE(sink.intraLinks.size() == 1);
  REQUIRE(sink.interLinks.size() == 1);
  CHECK(sink.intraLinks.front().layer == 1);
  CHECK(sink.interLinks.front().sourceLayer == 1);
  CHECK(sink.interLinks.front().node == 1);
  CHECK(sink.interLinks.front().targetLayer == 2);
}

TEST_CASE("JSON parser rejects full multilayer edge with one layer [fast][core][parser][json]")
{
  FakeInputSink sink;

  CHECK_THROWS_AS(
      parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/invalid/multilayer_full_one_layer.json"), sink, defaultInputOptions),
      std::runtime_error);
}

TEST_CASE("JSON parser rejects intra-inter inter-layer edge with source != target [fast][core][parser][json]")
{
  const std::string path = "json_intra_inter_bad_test.json";
  {
    std::ofstream out(path.c_str());
    out << R"({"format":"infomap-network","version":"1.0","type":"multilayer","multilayer":"intra-inter",)"
        << R"("edges":[{"layers":[1,2],"source":1,"target":2}]})";
  }

  FakeInputSink sink;
  CHECK_THROWS_AS(parseJsonNetworkFile(path, sink, defaultInputOptions), std::runtime_error);

  std::remove(path.c_str());
}

TEST_CASE("Network builds a higher-order state network from JSON [fast][core][parser][json]")
{
  // Two states (1, 2) on the same physical node 1 makes this genuinely
  // higher-order; the RFC state.json example uses an identity mapping that the
  // core (correctly) does not treat as memory input.
  const std::string path = "json_state_higher_order_test.json";
  {
    std::ofstream out(path.c_str());
    out << R"({"format":"infomap-network","version":"1.0","type":"state",)"
        << R"("states":[{"id":1,"node":1},{"id":2,"node":1},{"id":3,"node":2}],)"
        << R"("edges":[{"source":1,"target":3},{"source":2,"target":3}]})";
  }

  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(path);

  CHECK(network.haveMemoryInput());
  CHECK(network.numNodes() == 3);
  CHECK(network.numPhysicalNodes() == 2);

  std::remove(path.c_str());
}

TEST_CASE("Network builds a multilayer network from JSON [fast][core][parser][json]")
{
  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/json/multilayer_intra.json"));

  CHECK(network.haveMemoryInput());
  CHECK(network.isMultilayerNetwork());
}

TEST_CASE("JSON parser emits embedded meta events [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/standard.json"), sink, defaultInputOptions);

  REQUIRE(sink.metaDataRows.size() == 2);
  CHECK(sink.metaDataRows.front().size() == 1);
  CHECK(sink.metaDataRows.front().front() == 10);
  CHECK(sink.metaDataRows.back().front() == 20);
}

TEST_CASE("Network loads embedded meta from JSON (presence enables, like set_meta_data) [fast][core][parser][json]")
{
  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/json/standard.json"));

  CHECK(network.numMetaDataColumns() == 1);
  CHECK(network.metaData().size() == 2);
  CHECK(network.metaData().at(1).front() == 10);
  CHECK(network.metaData().at(2).front() == 20);
}

TEST_CASE("Meta data with another number of dimensions is refused without being stored [fast][core][parser]")
{
  Network network(Config("--silent", false));
  network.addMetaData(1, std::vector<int> { 1, 2 });
  CHECK_THROWS_AS(network.addMetaData(1, std::vector<int> { 3 }), std::runtime_error);
  CHECK_THROWS_AS(network.addMetaData(2, std::vector<int> { 3 }), std::runtime_error);
  CHECK(network.metaData().size() == 1);
  CHECK(network.metaData().at(1) == std::vector<int> { 1, 2 });
}

TEST_CASE("JSON parser emits node initial-partition paths [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/standard.json"), sink, defaultInputOptions);

  REQUIRE(sink.initialPaths.size() == 2);
  CHECK(sink.initialPaths.front().id == 1);
  CHECK(sink.initialPaths.front().path == std::vector<unsigned int> { 1 });
  CHECK_FALSE(sink.initialPaths.front().stateLevel);
  CHECK(sink.initialPaths.back().path == std::vector<unsigned int> { 1, 2 });
}

TEST_CASE("JSON parser emits state-level initial-partition paths [fast][core][parser][json]")
{
  FakeInputSink sink;

  parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/state.json"), sink, defaultInputOptions);

  REQUIRE(sink.initialPaths.size() == 2);
  CHECK(sink.initialPaths.front().stateLevel);
  CHECK(sink.initialPaths.front().path == std::vector<unsigned int> { 1 });
  CHECK(sink.initialPaths.back().path == std::vector<unsigned int> { 1, 2 });
}

TEST_CASE("JSON parser rejects path on a multilayer node [fast][core][parser][json]")
{
  FakeInputSink sink;

  CHECK_THROWS_AS(
      parseJsonNetworkFile(infomap::test::repoPath("test/fixtures/networks/json/invalid/multilayer_node_path.json"), sink, defaultInputOptions),
      std::runtime_error);
}

TEST_CASE("Network retains embedded initial-partition paths from JSON [fast][core][parser][json]")
{
  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/json/twotriangles_paths.json"));

  CHECK(network.initialPartitionPaths().size() == 6);
}

TEST_CASE("External --meta-data composes with a JSON network [fast][core][parser][json]")
{
  const std::string meta = "json_external_meta_test.meta";
  {
    std::ofstream out(meta.c_str());
    out << "1 5\n2 5\n3 7\n";
  }

  Config config;
  config.silent = true;
  Network network(config);

  network.readInputData(infomap::test::repoPath("test/fixtures/networks/json/standard_minimal.json"));
  network.readMetaData(meta);

  CHECK(network.numMetaDataColumns() == 1);
  CHECK(network.metaData().size() == 3);
  CHECK(network.metaData().at(3).front() == 7);

  std::remove(meta.c_str());
}

} // namespace

// Four intake paths accepted values they should reject, and each accepted value was
// then reinterpreted as a *different* network -- a phantom node, two physical nodes
// merged into one, a NaN codelength (#909). In every case a sibling path in the same
// codebase already validated correctly.

TEST_CASE("Negative node ids are rejected rather than wrapped [fast][core][parser]")
{
  // `istream >> unsigned` accepts a leading '-' and stores the value modulo 2^32, so
  // "-2" became 4294967294: a phantom zero-flow node in its own module, while the
  // real node 2 silently lost its name. The link rows never had this problem, since
  // they parse ids by hand.
  const std::string path = "vertices_negative_id_test.net";
  {
    std::ofstream out(path.c_str());
    out << "*Vertices 3\n1 \"a\"\n-2 \"b\"\n3 \"c\"\n*Edges\n1 2 1\n2 3 1\n";
  }

  FakeInputSink sink;
  CHECK_THROWS_AS(parseNetworkFile(path, sink, defaultInputOptions), std::runtime_error);
  try {
    FakeInputSink retry;
    parseNetworkFile(path, retry, defaultInputOptions);
  } catch (const std::runtime_error& e) {
    const std::string message = e.what();
    // The message has to name the token, or the reader cannot find the bad line.
    CHECK(message.find("-2") != std::string::npos);
  }

  std::remove(path.c_str());
}

TEST_CASE("Node id tokens must be exactly a non-negative integer [fast][core][parser]")
{
  const auto parses = [](const std::string& idToken) {
    const std::string path = "vertices_id_token_test.net";
    {
      std::ofstream out(path.c_str());
      out << "*Vertices 2\n" << idToken << " \"a\"\n2 \"b\"\n*Edges\n1 2 1\n";
    }
    FakeInputSink sink;
    bool ok = true;
    try {
      parseNetworkFile(path, sink, defaultInputOptions);
    } catch (const std::runtime_error&) {
      ok = false;
    }
    std::remove(path.c_str());
    return ok;
  };

  // The reference is what the link rows accept: parseUnsigned in InputRows.h is the reader
  // that was already right, so the *Vertices reader has to agree with it token for
  // token. Verified against the link rows for every case here -- "+1" is accepted
  // because they accept it, and "1x"/"1.5" are refused because they refuse those.
  CHECK(parses("1"));
  CHECK(parses("0"));
  CHECK(parses("+1")); // a leading plus, which the link rows allow
  CHECK(parses("+4294967295"));
  CHECK(parses("4294967295")); // the largest id that fits
  CHECK(parses("0000000000000000000000000000000000000042")); // leading zeros are fine
  CHECK_FALSE(parses("-2"));
  CHECK_FALSE(parses("+")); // a sign with no digits
  CHECK_FALSE(parses("++1"));
  CHECK_FALSE(parses("4294967296")); // one past the top, previously wrapped to 0
  CHECK_FALSE(parses("2x"));
  CHECK_FALSE(parses("1.5"));
  // Long digit strings, including values that would wrap a 64-bit accumulator. The
  // parser bounds the result after every digit rather than once at the end, so it
  // gives up by the eleventh digit; moving that check out of the loop would make
  // these accept a wrapped value instead.
  CHECK_FALSE(parses("18446744073709551616")); // 2^64
  CHECK_FALSE(parses("18446744073709551620")); // 2^64 + 4
  CHECK_FALSE(parses("42949672960000000000000000000000000000"));
}

TEST_CASE("JSON fields inside nested objects do not reach the node or edge (#1451) [fast][core][parser][json]")
{
  // The number and string handlers matched on the last key seen, including keys
  // inside a nested object, so {"attrs":{"weight":50}} set the edge weight and
  // {"attrs":{"id":4}} re-targeted the node, after a note saying they were ignored.
  const std::string path = "json_nested_fields_test.json";
  {
    std::ofstream out(path.c_str());
    out << R"({"format":"infomap-network","version":"1.0","directed":false,)"
        << R"("nodes":[{"id":1,"name":"a","attrs":{"id":4,"weight":9,"name":"x"}},)"
        << R"({"id":2,"name":"b","tags":[{"name":"q"},"y",7]},{"id":3,"name":"c","path":[1,2]}],)"
        << R"("edges":[{"source":1,"target":2,"attrs":{"weight":50,"source":7}},{"source":2,"target":3,"list":[8,{"weight":8}]}]})";
  }

  FakeInputSink sink;
  parseJsonNetworkFile(path, sink, defaultInputOptions);
  std::remove(path.c_str());

  REQUIRE(sink.vertices.size() == 3);
  CHECK(sink.vertices[0].id == 1);
  CHECK(sink.vertices[0].name == "a");
  CHECK_FALSE(sink.vertices[0].hasWeight);
  CHECK(sink.vertices[1].id == 2);
  CHECK(sink.vertices[1].name == "b");
  CHECK(sink.vertices[2].name == "c");

  // The element's own path array is still read.
  REQUIRE(sink.initialPaths.size() == 1);
  CHECK(sink.initialPaths[0].id == 3);
  CHECK(sink.initialPaths[0].path == std::vector<unsigned int> { 1, 2 });

  REQUIRE(sink.links.size() == 2);
  CHECK(sink.links[0].source == 1);
  CHECK(sink.links[0].target == 2);
  CHECK(sink.links[0].weight == doctest::Approx(1.0));
  CHECK(sink.links[1].weight == doctest::Approx(1.0));
}

TEST_CASE("Text node and state weights must be finite and non-negative (#1437) [fast][core][parser]")
{
  // *States read the weight with strtod and only checked the sign, so nan and inf
  // passed and the run failed later on a degenerate flow. *Vertices read it with
  // `>> double`, which fails on nan, so the node silently kept weight 1.
  const auto parse = [](const std::string& body, std::string& message) {
    const std::string path = "text_node_weight_test.net";
    {
      std::ofstream out(path.c_str());
      out << body;
    }
    FakeInputSink sink;
    bool ok = true;
    try {
      parseNetworkFile(path, sink, defaultInputOptions);
    } catch (const std::runtime_error& e) {
      ok = false;
      message = e.what();
    }
    std::remove(path.c_str());
    return ok;
  };

  std::string message;
  CHECK(parse("*Vertices 2\n1 \"a\" 2.5\n2 \"b\"\n*Edges\n1 2\n", message));
  CHECK(parse("*Vertices 2\n1 a 0\n2 b 1\n*Edges\n1 2\n", message));
  CHECK(parse("*States\n1 1 2.5\n2 2\n*Links\n1 2\n", message));

  for (const std::string weight : { "nan", "inf", "-inf", "-1" }) {
    INFO(weight);
    message.clear();
    CHECK_FALSE(parse("*Vertices 2\n1 \"a\" " + weight + "\n2 \"b\" 1\n*Edges\n1 2\n", message));
    CHECK(message.find("finite and non-negative") != std::string::npos);
    CHECK(message.find("node 1") != std::string::npos);
    CHECK(message.find("\"a\"") != std::string::npos); // the whole line, not what follows the name

    message.clear();
    CHECK_FALSE(parse("*Vertices 2\n1 a " + weight + "\n2 b 1\n*Edges\n1 2\n", message));
    CHECK(message.find("node 1") != std::string::npos);

    message.clear();
    CHECK_FALSE(parse("*States\n1 1 " + weight + "\n2 2 1\n*Links\n1 2\n", message));
    CHECK(message.find("state node 1") != std::string::npos);
  }
}

TEST_CASE("JSON node and state weights must be finite and non-negative [fast][core][parser][json]")
{
  // The text parser rejects a negative *Vertices weight and the repo's own schema
  // sets weight.minimum 0, but the SAX parser stored it verbatim. addPhysicalNode
  // assigns it as-is -- unlike addLink, the documented funnel that rejects these --
  // so the run failed later in the flow guard, with a message about bipartite
  // teleportation that has nothing to do with the cause.
  const auto parses = [](const std::string& body) {
    const std::string path = "json_weight_sign_test.json";
    {
      std::ofstream out(path.c_str());
      out << body;
    }
    FakeInputSink sink;
    bool ok = true;
    try {
      parseJsonNetworkFile(path, sink, defaultInputOptions);
    } catch (const std::runtime_error&) {
      ok = false;
    }
    std::remove(path.c_str());
    return ok;
  };

  const std::string header = R"({"format":"infomap-network","version":"1.0",)";

  CHECK(parses(header + R"("nodes":[{"id":1,"weight":2.0}],"edges":[{"source":1,"target":2}]})"));
  CHECK(parses(header + R"("nodes":[{"id":1,"weight":0.0}],"edges":[{"source":1,"target":2}]})"));
  CHECK_FALSE(parses(header + R"("nodes":[{"id":1,"weight":-1.0}],"edges":[{"source":1,"target":2}]})"));
  CHECK_FALSE(parses(header + R"("states":[{"id":1,"node":1,"weight":-2.5}],"links":[{"source":1,"target":2}]})"));
}

TEST_CASE("A JSON value of the wrong type is refused and named [fast][core][parser][json]")
{
  const auto parse = [](const std::string& fields) {
    const std::string path = "json_wrong_type_test.json";
    {
      std::ofstream out(path.c_str());
      out << R"({"format":"infomap-network","version":"1.0",)" << fields << "}";
    }
    auto sink = std::make_unique<FakeInputSink>();
    try {
      parseJsonNetworkFile(path, *sink, defaultInputOptions);
    } catch (const std::runtime_error&) {
      std::remove(path.c_str());
      throw;
    }
    std::remove(path.c_str());
    return sink;
  };
  const std::string edges = R"("edges":[{"source":1,"target":2}])";

  const std::vector<std::pair<std::string, const char*>> refused = {
    { R"("edges":[{"source":1,"target":2},{"source":1,"target":2,"weight":null}])", "Invalid JSON field edges[1].weight: expected a number, got null" },
    { R"("edges":[{"source":"1","target":2}])", "Invalid JSON field edges[0].source: expected a number, got a string" },
    { R"("edges":[{"source":1,"target":2,"layers":[1]}])", "Invalid JSON field edges[0].layers: layers require \"type\": \"multilayer\"" },
    { R"("edges":[[1,2]])", "Invalid JSON value edges[0]: expected an object, got an array" },
    { R"("edges":{})", "Invalid JSON field 'edges': expected an array, got an object" },
    { R"("nodes":[])", "infomap-network is missing the required 'edges' field" },
    { R"("nodes":null,)" + edges, "Invalid JSON field 'nodes': expected an array, got null" },
    { R"("nodes":[{"id":1,"name":7}],)" + edges, "Invalid JSON field nodes[0].name: expected a string, got a number" },
    { R"("nodes":[{"id":1,"label":"a"}],)" + edges, "Invalid JSON field nodes[0].label: the name of a node is given as 'name'" },
    { R"("nodes":[{"id":1,"path":["1"]}],)" + edges, "Invalid JSON field nodes[0].path[]: expected a number, got a string" },
    { R"("nodes":[{"id":1,"path":[]}],)" + edges, "Invalid JSON field nodes[0].path: expected at least one module" },
    { R"("states":[{"id":1,"node":1,"meta":1}],)" + edges, "Invalid JSON field states[0].meta: metadata is given on nodes[]" },
    { R"("directed":"true",)" + edges, "Invalid JSON field 'directed': expected a boolean, got a string" },
    { R"("type":null,)" + edges, "Invalid JSON field 'type': expected a string, got null" },
    { R"("layers":[1],)" + edges, "Invalid JSON field 'layers': layers are given on each edge, as edges[].layers" },
    { R"("type":"bipartite","bipartiteStartId":-1,)" + edges, "Invalid bipartiteStartId '-1' (must be a non-negative integer <= 4294967295)" },
    { R"("type":"bipartite","bipartiteStartId":1.5,)" + edges, "Invalid bipartiteStartId '1.5' (must be a non-negative integer <= 4294967295)" },
  };
  for (const auto& document : refused) {
    CAPTURE(document.first);
    CHECK_THROWS_WITH_AS(parse(document.first), document.second, std::runtime_error);
  }

  // An integral double is an integer here too, as it is for the ids.
  CHECK(parse(R"("type":"bipartite","bipartiteStartId":2.0,)" + edges)->bipartiteStartId == 2);
  // The type of an unknown field does not matter.
  CHECK(parse(R"("comment":null,"edges":[{"source":1,"target":2,"tags":["a",null]}])")->links.size() == 1);
}

TEST_CASE("A JSON node without a name keeps its id as name [fast][core][parser][json]")
{
  const std::string path = "json_unnamed_node_test.json";
  {
    std::ofstream out(path.c_str());
    out << R"({"format":"infomap-network","version":"1.0","nodes":[{"id":1},{"id":2,"weight":2},{"id":3,"name":"c"},{"id":4,"name":""}],"edges":[{"source":1,"target":2}]})";
  }
  Config config;
  config.silent = true;
  Network network(config);
  network.readInputData(path);
  std::remove(path.c_str());

  CHECK(network.numNodes() == 4);
  CHECK(network.names() == std::map<unsigned int, std::string> { { 3, "c" }, { 4, "" } });
}

TEST_CASE("addMultilayerNode records the state node name it is given [fast][core][network]")
{
  // The bindings' multilayer import paths build their state nodes here, not via
  // addStateNode, so a per-state name from a networkx/igraph graph had nowhere
  // to go and Result.state_names came back empty for multilayer input (#798).
  Config config;
  config.silent = true;
  Network network(config);

  CHECK(network.addMultilayerNode(7u, { 1u, 3u }, 1.0, "alpha in layer 1") == 7u);
  CHECK(network.nodes().at(7u).name.str() == "alpha in layer 1");
  CHECK(network.nodes().at(7u).layerId == 1u);
  CHECK(network.nodes().at(7u).physicalId == 3u);

  // As with addStateNode, the name is fixed when the node is created: a repeat
  // for the same (layer, physical node) returns the existing state node and
  // keeps its name.
  CHECK(network.addMultilayerNode(7u, { 1u, 3u }, 1.0, "renamed") == 7u);
  CHECK(network.nodes().at(7u).name.str() == "alpha in layer 1");

  // The unnamed overload behaves as before.
  CHECK(network.addMultilayerNode(8u, { 2u, 3u }, 1.0) == 8u);
  CHECK(network.nodes().at(8u).name.empty());
}

TEST_CASE("Matchable multilayer ids reject a physical id that would wrap [fast][core][crash]")
{
  // The state id is `physId << (ceil(log2(N)) + 1) | layerId`, and only layerId was
  // checked. With N = 2 the shift is 2, so 2147483748 << 2 is 400 -- exactly
  // 100 << 2. addMultilayerNode then aliased the second physical node onto the
  // first: a node vanished from the partition and every flow moved, at exit 0.
  Config config;
  config.silent = true;
  config.matchableMultilayerIds = 2;
  Network network(config);

  network.addMultilayerLink({ 1, 100 }, { 1, 7 }, 1.0);
  CHECK_THROWS_AS(network.addMultilayerLink({ 1, 2147483748u }, { 1, 7 }, 1.0), std::runtime_error);

  // The bound is the shift, not an arbitrary ceiling: the largest id that still
  // fits is accepted.
  Config safeConfig;
  safeConfig.silent = true;
  safeConfig.matchableMultilayerIds = 2;
  Network safeNetwork(safeConfig);
  const unsigned int largestFitting = (1u << 30) - 1;
  CHECK_NOTHROW(safeNetwork.addMultilayerLink({ 1, largestFitting }, { 1, 7 }, 1.0));
  CHECK_THROWS_AS(safeNetwork.addMultilayerLink({ 1, 1u << 30 }, { 1, 7 }, 1.0), std::runtime_error);
}

TEST_CASE("Meta categories must be non-negative and fit an int [fast][core][parser]")
{
  // The categories land in a vector<int>, and `>> unsigned` took "-1" as 4294967295
  // which became -1 again on the way in -- so two different files produced the same
  // category with no complaint. The bound is int, not unsigned, for the same reason.
  const auto parses = [](const std::string& metaLine) {
    // Only the .meta file: parseMetaDataInput never reads the network.
    const std::string meta = "meta_category_test.meta";
    {
      std::ofstream out(meta.c_str());
      out << metaLine << "\n2 1\n";
    }
    FakeInputSink sink;
    bool ok = true;
    try {
      parseMetaDataFile(meta, sink);
    } catch (const std::runtime_error&) {
      ok = false;
    }
    std::remove(meta.c_str());
    return ok;
  };

  CHECK(parses("1 0"));
  CHECK(parses("1 2147483647")); // the largest category that fits an int
  // An inline '#' ends the line, as it does for the link rows. Reading the
  // categories as unsigned used to give this for free (the stream failed on '#'
  // and quietly ended the loop), so validating the tokens has to keep it.
  CHECK(parses("1 0 # a trailing comment"));
  CHECK(parses("1 0#tight"));
  CHECK_FALSE(parses("1 -1"));
  CHECK_FALSE(parses("1 2147483648")); // fits an unsigned, not an int
  CHECK_FALSE(parses("1 4294967295")); // previously arrived as -1
  CHECK_FALSE(parses("1 x"));
}

TEST_CASE("A shift past 32 bits reports the shift, not an id bound of zero [fast][core][crash]")
{
  // Config::adaptDefaults refuses a largest-layer-id this big, but a caller that
  // builds a Network directly never goes through it -- and there the id bound
  // computes to 0, so every id was reported as "must be below 0", which describes
  // neither the cause nor a fix.
  Config config;
  config.silent = true;
  config.matchableMultilayerIds = 1u << 31;
  Network network(config);

  try {
    network.addMultilayerLink({ 1, 1 }, { 1, 2 }, 1.0);
    FAIL("expected the out-of-range shift to be rejected");
  } catch (const std::runtime_error& e) {
    const std::string message = e.what();
    MESSAGE(message);
    CHECK(message.find("32-bit") != std::string::npos);
    CHECK(message.find("must be below 0") == std::string::npos);
    // The bound is spelled out, not left as an expression for the reader to
    // evaluate: "reduce it so ceil(log2(largest layer id)) + 1 is below 32" is a
    // constant dressed as homework, and the sibling message in Config already
    // prints the number.
    const std::string bound = std::to_string(Config::maxMatchableMultilayerIds);
    CHECK(message.find(bound) != std::string::npos);
    CHECK(message.find("log2") == std::string::npos);
  }
}

TEST_CASE("A largest-layer-id that would shift past 32 bits is rejected [fast][core][config]")
{
  // ceil(log2(N)) + 1 >= 32 is undefined behaviour, and in practice changed the
  // flows even for single-digit node ids at exit 0.
  Config config;
  config.silent = true;
  config.noFileOutput = true;
  config.matchableMultilayerIds = 1u << 31;
  CHECK_THROWS_AS(config.adaptDefaults(), std::runtime_error);

  Config atTheBound;
  atTheBound.silent = true;
  atTheBound.noFileOutput = true;
  atTheBound.matchableMultilayerIds = 1u << 30;
  CHECK_NOTHROW(atTheBound.adaptDefaults());
}

#ifndef _WIN32
TEST_CASE("A network read from a pipe is the network in the file [fast][core][parser]")
{
  // Larger than one read, so a reader that opens the path twice loses a part of it
  // rather than all of it.
  std::string links;
  for (int i = 1; i <= 20000; ++i)
    links += std::to_string(i) + " " + std::to_string(i + 1) + "\n";
  std::string jsonLinks;
  for (int i = 1; i <= 5000; ++i)
    jsonLinks += (i > 1 ? "," : "") + std::string("{\"source\":") + std::to_string(i) + ",\"target\":" + std::to_string(i + 1) + "}";

  std::string content;
  SUBCASE("text") { content = links; }
  SUBCASE("text smaller than one read") { content = "1 2\n2 3\n"; }
  SUBCASE("json with the header last") { content = "\n {\"edges\":[" + jsonLinks + "],\"format\":\"infomap-network\",\"version\":\"1.0\"}"; }

  const std::string filePath = "input_file_regular_test.net";
  const std::string pipePath = "input_file_pipe_test.net";
  std::remove(pipePath.c_str());
  {
    std::ofstream out(filePath, std::ios::binary);
    out << content;
  }
  REQUIRE(mkfifo(pipePath.c_str(), 0600) == 0);

  Network fromFile;
  fromFile.readInputData(filePath);

  std::thread writer([&] {
    std::ofstream out(pipePath, std::ios::binary);
    out << content;
  });
  Network fromPipe;
  fromPipe.readInputData(pipePath);
  writer.join();

  CHECK(fromPipe.numNodes() == fromFile.numNodes());
  CHECK(fromPipe.numLinks() == fromFile.numLinks());
  CHECK(fromPipe.inputIdentity().hash == fromFile.inputIdentity().hash);
  CHECK(fromPipe.inputIdentity().size == content.size());
  CHECK(fromFile.inputIdentity().hash == infomap::networkFingerprint(filePath));

  std::remove(filePath.c_str());
  std::remove(pipePath.c_str());
}
#endif

namespace {

// What the number reader returns for `text`: whether it read a number, the
// number, and how many characters it took.
struct ReadNumber {
  bool read = false;
  double value = 0.0;
  std::size_t length = 0;
};

ReadNumber readNumber(const std::string& text)
{
  ReadNumber result;
  const char* p = text.c_str();
  result.read = infomap::input::parseOptionalDouble(p, result.value);
  result.length = static_cast<std::size_t>(p - text.c_str());
  return result;
}

const char* const NUMBER_TEXTS[] = {
  "1", "0", "-0", "+1.5", ".5", "5.", "1e5", "1E-5", "2.5e-07", "0.5E1", "5.e-1", ".5e5",
  "1e22", "1e23", "1e-22", "1e-23", "1e308", "1e309", "-1e309", "1e-320", "1e-400",
  "123456789012345", "1234567890123456", "12345678901234567890", "9007199254740993",
  "0.1234567890123456789", "1.7976931348623157e308", "2.2250738585072014e-308", "4.9e-324",
  "0.000000000000000000000000000001", "100000000000000000000000000000", "00012.500",
  "1e0000000000000000005", "1e99999999999", "-1e-99999999999",
  "2.5abc", "1e", "1e+", "1e5x", "1.5.5", "1,5", "1 2", "1#c", "inf", "-Infinity", "NAN"
};

TEST_CASE("IdMap keeps the entries of a std::map in the same order [fast][core][network]")
{
  // Ids in order, in reverse and shuffled, each with duplicates, read between insertions
  for (const unsigned int multiplier : { 1u, 996u, 577u }) {
    INFO(multiplier);
    infomap::IdMap<std::string> entries;
    std::map<unsigned int, std::string> expected;
    for (unsigned int i = 0; i < 2000; ++i) {
      const unsigned int id = i * multiplier % 997;
      const auto value = std::to_string(i);
      const auto added = entries.emplace(id, value);
      const auto reference = expected.emplace(id, value);
      REQUIRE(added.second == reference.second);
      REQUIRE(added.first->first == id);
      REQUIRE(added.first->second == reference.first->second);
      if (i % 100 == 0)
        REQUIRE(std::equal(entries.begin(), entries.end(), expected.begin()));
    }
    CHECK(entries.size() == expected.size());
    CHECK(entries.maxId() == expected.rbegin()->first);
    CHECK(std::equal(entries.begin(), entries.end(), expected.begin()));
    CHECK(entries.at(500) == expected.at(500));
    CHECK(entries.count(997) == 0);
    CHECK(entries.lower_bound(997) == static_cast<const infomap::IdMap<std::string>&>(entries).end());
    CHECK_THROWS_AS(entries.at(997), std::out_of_range);
    entries.clear();
    CHECK(entries.empty());
    CHECK(entries.emplace(3, "again").second);
  }
}

} // namespace

TEST_CASE("The number reader gives the double strtod gives in the C locale")
{
  for (const char* text : NUMBER_TEXTS) {
    CAPTURE(text);
    char* end = nullptr;
    const double expected = std::strtod(text, &end);
    const ReadNumber got = readNumber(text);
    REQUIRE(got.read);
    CHECK(got.length == static_cast<std::size_t>(end - text));
    if (std::isnan(expected))
      CHECK(std::isnan(got.value));
    else
      CHECK(std::memcmp(&got.value, &expected, sizeof expected) == 0);
  }
}

TEST_CASE("The number reader takes no text that is not a number")
{
  for (const char* text : { "", "   ", "# 1.5", ".", "-", "+", "e5", ".e5", "abc", "--1", "+-1", ",5" }) {
    CAPTURE(text);
    CHECK_FALSE(readNumber(text).read);
  }
  CHECK_THROWS_WITH_AS(readNumber("0x10"), doctest::Contains("hexadecimal"), std::runtime_error);
  CHECK_THROWS_AS(readNumber("-0X1p3"), std::runtime_error);
}

TEST_CASE("A compacted IdMap keeps its entries and takes new ones [fast][core][network]")
{
  infomap::IdMap<int> entries;
  for (unsigned int id : { 5u, 1u, 9u, 3u })
    entries.emplace(id, static_cast<int>(10 * id));
  const int* five = &entries.at(5);
  entries.emplace(4u, 40); // builds the index again after the sort
  entries.compact();

  CHECK(five == &entries.at(5));
  CHECK_FALSE(entries.emplace(3u, 0).second);
  CHECK(entries.emplace(2u, 20).second);
  std::vector<unsigned int> ids;
  for (const auto& entry : entries) {
    ids.push_back(entry.first);
    CHECK(entry.second == static_cast<int>(10 * entry.first));
  }
  CHECK(ids == std::vector<unsigned int> { 1, 2, 3, 4, 5, 9 });
}

TEST_CASE("The nodes of the layers are found by layer and node, and listed in order [fast][core][network][multilayer]")
{
  infomap::LayerNodes nodes;
  CHECK(nodes.empty());
  CHECK(nodes.findIndexed({ 1, 2 }) == nullptr);
  // Ids that share their low or high half, up to the largest
  const unsigned int max = std::numeric_limits<unsigned int>::max();
  const std::vector<std::array<unsigned int, 2>> added { { { 2, 1 } }, { { 1, 2 } }, { { max, 0 } }, { { 0, max } }, { { 1, 1 } }, { { max, max } } };
  unsigned int stateId = 10;
  for (const auto& node : added) {
    CHECK(nodes.findIndexed({ node[0], node[1] }) == nullptr);
    nodes.add({ node[0], node[1] }, stateId++);
    REQUIRE(nodes.findIndexed({ node[0], node[1] }) != nullptr);
  }
  nodes.compact();
  CHECK(nodes.size() == added.size());
  for (unsigned int i = 0; i < added.size(); ++i)
    CHECK(nodes.at({ added[i][0], added[i][1] }) == 10 + i);
  CHECK(nodes.find({ 2, 2 }) == nullptr);
  CHECK_THROWS_AS(nodes.at({ 0, 0 }), std::out_of_range);

  auto sorted = added;
  std::sort(sorted.begin(), sorted.end());
  std::vector<std::array<unsigned int, 2>> listed;
  nodes.forEach([&](infomap::LayerNode node, unsigned int) { listed.push_back({ { node.layer, node.node } }); });
  CHECK(listed == sorted);

  // And it takes more after that
  nodes.add({ 1, 3 }, 99);
  CHECK(nodes.at({ 1, 3 }) == 99);
  CHECK(nodes.at({ 2, 1 }) == 10);
}

TEST_CASE("The name of a state node is copied, moved and replaced as a string [fast][core][network]")
{
  using NodeName = infomap::StateNetwork::NodeName;
  NodeName none;
  CHECK(none.empty());
  CHECK(none.str() == "");
  CHECK(NodeName(std::string()).empty());

  NodeName name(std::string("a"));
  NodeName copy(name);
  name = std::string("b");
  CHECK(copy.str() == "a");
  CHECK(name.str() == "b");
  const NodeName moved(std::move(name));
  CHECK(moved.str() == "b");
  copy = none;
  CHECK(copy.empty());
}

TEST_CASE("The number reader does not follow the locale of the process")
{
  const std::string saved = std::setlocale(LC_ALL, nullptr);
  const char* found = nullptr;
  for (const char* name : { "de_DE.UTF-8", "sv_SE.UTF-8", "fr_FR.UTF-8", "German_Germany", "de_DE" }) {
    if (std::setlocale(LC_ALL, name) != nullptr && std::strcmp(std::localeconv()->decimal_point, ",") == 0) {
      found = name;
      break;
    }
  }
  if (found == nullptr) {
    std::setlocale(LC_ALL, saved.c_str());
    MESSAGE("no locale with a decimal comma is installed");
    return;
  }
  // Under this locale strtod reads "2.5e-07" as 2. One text for the fast path,
  // one with too many digits for it.
  const ReadNumber fast = readNumber("2.5e-07");
  const ReadNumber slow = readNumber("0.12345678901234567890e1");
  const ReadNumber comma = readNumber("1,5");
  std::setlocale(LC_ALL, saved.c_str());
  CHECK(fast.value == 2.5e-07);
  CHECK(fast.length == 7);
  CHECK(slow.value == 0.12345678901234567890e1);
  CHECK(comma.value == 1.0);
  CHECK(comma.length == 1);
}

TEST_CASE("A link line with a weight that cannot be read is refused")
{
  const auto parseLink = [](const std::string& line) { return parseNetworkText(line)->links.at(0); };

  CHECK(parseLink("1 2").weight == 1.0);
  CHECK(parseLink("1 2  ").weight == 1.0);
  CHECK(parseLink("1 2 # comment").weight == 1.0);
  CHECK(parseLink("1 2#comment").weight == 1.0);
  CHECK(parseLink("1 2 1.5").weight == 1.5);
  CHECK(parseLink("1\t2\t2.5e-3").weight == 2.5e-3);
  CHECK(parseLink("1 2 .5#comment").weight == 0.5);
  // A column after the weight is not the weight.
  CHECK(parseLink("1 2 1.5 2019").weight == 1.5);

  for (const char* line : { "1 2 1,5", "1 2 true", "1 2 abc", "1 2 2.5abc", "1 2 1e", "1 2 [object Object]", "1 2 -", "1 2 ," }) {
    CAPTURE(line);
    CHECK_THROWS_WITH_AS(parseLink(line), doctest::Contains("is not a number"), std::runtime_error);
  }
  for (const char* line : { "1 2n", "1 2n 1", "1 2,3", "1 2.5" }) {
    CAPTURE(line);
    CHECK_THROWS_WITH_AS(parseLink(line), doctest::Contains("must be followed by a blank"), std::runtime_error);
  }
}

TEST_CASE("A multilayer link line with a weight that cannot be read is refused")
{
  const auto parseMultilayerLink = [](const std::string& line) { return parseNetworkText("*Multilayer\n" + line)->multilayerLinks.at(0); };
  const auto parseMultilayerIntraLink = [](const std::string& line) { return parseNetworkText("*Intra\n" + line)->intraLinks.at(0); };
  const auto parseMultilayerInterLink = [](const std::string& line) { return parseNetworkText("*Inter\n" + line)->interLinks.at(0); };

  CHECK(parseMultilayerLink("1 2 2 3").weight == 1.0);
  CHECK(parseMultilayerLink("1 2 2 3 0.5").weight == 0.5);
  CHECK(parseMultilayerIntraLink("1 2 3 0.5").weight == 0.5);
  CHECK(parseMultilayerInterLink("1 2 3 0.5").weight == 0.5);
  CHECK_THROWS_AS(parseMultilayerLink("1 2 2 3 0,5"), std::runtime_error);
  CHECK_THROWS_AS(parseMultilayerIntraLink("1 2 3 heavy"), std::runtime_error);
  CHECK_THROWS_AS(parseMultilayerInterLink("1 2 3 0.5x"), std::runtime_error);
}

TEST_CASE("The row reader skips blank lines and comments and stops at a heading [fast][core][parser]")
{
  using infomap::input::RowReader;
  using Rows = std::vector<std::pair<unsigned int, std::string>>;
  const std::string text = "# c\n\n1 2\r\n \t\r\n 3 4\n*Links 5\n6 7\n#\n*Edges";

  const auto readAll = [](RowReader& rows) {
    Rows found;
    while (rows.next())
      found.emplace_back(rows.lineNumber(), rows.line());
    return found;
  };

  SUBCASE("a heading ends the rows, and the next reader starts after it")
  {
    std::istringstream file(text);
    RowReader first(file);
    CHECK(readAll(first) == Rows { { 3, "1 2\r" }, { 5, " 3 4" } });
    CHECK(first.heading() == "*Links 5");
    RowReader second(file);
    CHECK(readAll(second) == Rows { { 1, "6 7" } });
    CHECK(second.heading() == "*Edges");
    RowReader third(file);
    CHECK_FALSE(third.next());
    CHECK(third.heading().empty());
  }
  SUBCASE("headings are skipped on request")
  {
    std::istringstream file(text);
    RowReader rows(file, RowReader::Headings::skip);
    CHECK(readAll(rows) == Rows { { 3, "1 2\r" }, { 5, " 3 4" }, { 7, "6 7" } });
    CHECK(rows.heading().empty());
  }
  SUBCASE("the last row is no heading, with or without a line break after it")
  {
    for (const std::string end : { "", "\n" }) {
      std::istringstream file("1 2" + end);
      RowReader rows(file);
      CHECK(readAll(rows) == Rows { { 1, "1 2" } });
      CHECK(rows.heading().empty());
    }
  }
}

TEST_CASE("A node row with a weight that cannot be read is refused [fast][core][parser]")
{
  const auto parseVertex = [](const std::string& line) { return parseNetworkText("*Vertices\n" + line)->vertices.at(0); };
  const auto parseState = [](const std::string& line) { return parseNetworkText("*States\n" + line)->stateNodes.at(0); };

  for (const char* line : { "1 \"a b\"", "1 \"a b\"  ", "1 \"a b\" # comment", "1 a", "1 a # comment" }) {
    CAPTURE(line);
    CHECK_FALSE(parseVertex(line).hasWeight);
    CHECK(parseVertex(line).weight == 1.0);
  }
  // A column after the weight is not the weight.
  for (const char* line : { "1 \"a b\" 0.5", "1 \"a b\"0.5", "1 a 0.5", "1 a 5e-1#comment", "1 \"a\" 0.5 0.7 ellipse" }) {
    CAPTURE(line);
    CHECK(parseVertex(line).hasWeight);
    CHECK(parseVertex(line).weight == 0.5);
  }
  for (const char* line : { "1 \"a\" 0,5", "1 \"a\" heavy", "1 \"a\" 0.5x", "1 \"a\" true", "1 Node One", "1 Node One 0.5" }) {
    CAPTURE(line);
    CHECK_THROWS_WITH_AS(parseVertex(line), doctest::Contains("Can't read the node weight"), std::runtime_error);
  }

  for (const char* line : { "1 2", "1 2 \"a b\"", "1 2\"a b\"", "1 2 # comment", "1 2#comment" }) {
    CAPTURE(line);
    CHECK(parseState(line).node.physicalId == 2);
    CHECK_FALSE(parseState(line).hasWeight);
  }
  for (const char* line : { "1 2 0.5", "1 2 \"a b\" 0.5", "1 2 \"a\" 0.5 7" }) {
    CAPTURE(line);
    CHECK(parseState(line).hasWeight);
    CHECK(parseState(line).node.weight == 0.5);
  }
  for (const char* line : { "1 2 0,5", "1 2 name", "1 2 \"a\" heavy", "1 2 \"a\" 0.5x" }) {
    CAPTURE(line);
    CHECK_THROWS_WITH_AS(parseState(line), doctest::Contains("Can't read the state node weight"), std::runtime_error);
  }
  for (const char* line : { "1 2.5", "1 2.5 \"a\"", "1 2n", "1 2,3", "1 2e1" }) {
    CAPTURE(line);
    CHECK_THROWS_WITH_AS(parseState(line), doctest::Contains("must be followed by a blank"), std::runtime_error);
  }
}

TEST_CASE("A bipartite start id that is not a non-negative integer is refused [fast][core][parser]")
{
  const auto startId = [](const std::string& heading) { return parseNetworkText(heading)->bipartiteStartId; };

  for (const char* heading : { "*Bipartite 5", "*bipartite\t5 ", "*Bipartite 5 # comment", "*Bipartite 5\r" }) {
    CAPTURE(heading);
    CHECK(startId(heading) == 5);
  }
  for (const char* heading : { "*Bipartite", "*Bipartite -1", "*Bipartite 2.5", "*Bipartite 5n", "*Bipartite five", "*Bipartite 4294967296" }) {
    CAPTURE(heading);
    CHECK_THROWS_WITH_AS(startId(heading), doctest::Contains("Can't parse bipartite start id"), std::runtime_error);
  }
}

TEST_CASE("A negative link weight is refused in every kind of input [fast][core][network][parser]")
{
  const std::string vertices = "*Vertices 3\n1 \"a\"\n2 \"b\"\n3 \"c\"\n";
  for (const std::string threshold : { "", " --weight-threshold 0.5" }) {
    for (const std::string links : {
             "*Links\n1 2 1\n2 3 -1\n",
             "*Multilayer\n1 1 1 2 1\n1 2 2 3 -1\n",
             "*Intra\n1 1 2 1\n1 2 3 -1\n",
             "*Intra\n1 1 2 1\n2 1 2 1\n*Inter\n1 2 2 -1\n",
         }) {
      CAPTURE(threshold);
      CAPTURE(links);
      const auto path = infomap::test::tempFilePath("infomap_negative_weight.net");
      {
        std::ofstream out(path);
        out << vertices << links;
      }
      infomap::InfomapWrapper im(infomap::test::defaultFlags("--no-infomap" + threshold));
      CHECK_THROWS_WITH_AS([&] { im.readInputData(path); im.run(); }(), doctest::Contains("Link weight must be finite and non-negative, got -1"), std::exception);
      std::remove(path.c_str());
    }
  }

  infomap::InfomapWrapper im(infomap::test::defaultFlags());
  CHECK_THROWS_AS(im.addMultilayerLink(1, 1, 1, 2, -1.0), std::invalid_argument);
}

TEST_CASE("Only a network that is all from one file is identified by it [fast][core]")
{
  infomap::InputIdentity first;
  first.hash = "first";
  infomap::InputIdentity second;
  second.hash = "second";

  infomap::NetworkSource source;
  CHECK_FALSE(source.identity().known());

  source.addFile(first);
  CHECK(source.identity().hash == "first");

  SUBCASE("a second file")
  {
    source.addFile(second);
    CHECK_FALSE(source.identity().known());
  }

  SUBCASE("a build call after the file, and another file after that")
  {
    source.addOther();
    CHECK_FALSE(source.identity().known());
    source.addFile(second);
    CHECK_FALSE(source.identity().known());
  }

  SUBCASE("an emptied network")
  {
    source.addOther();
    source.clear();
    source.addFile(second);
    CHECK(source.identity().hash == "second");
  }
}

TEST_CASE("A network knows the file it is from until it is changed [fast][core]")
{
  const std::string path = infomap::test::repoPath("examples/networks/twotriangles.net");
  infomap::Network network;
  network.readInputData(path);
  REQUIRE(network.source().identity().path == path);

  SUBCASE("what a run does to it is no change")
  {
    network.postProcessInputData();
    CHECK(network.source().identity().path == path);
  }

  SUBCASE("read again on its own")
  {
    network.addLink(1, 9);
    network.readInputData(path, false);
    CHECK(network.source().identity().path == path);
  }

  SUBCASE("changed")
  {
    SUBCASE("node") { network.addNode(9); }
    SUBCASE("state node") { network.addStateNode(9, 1); }
    SUBCASE("physical node") { network.addPhysicalNode(9); }
    SUBCASE("name") { network.addName(1, "a"); }
    SUBCASE("link") { network.addLink(1, 9); }
    SUBCASE("removed link") { network.removeLink(1, 2); }
    SUBCASE("multilayer node") { network.addMultilayerNode({ 1, 9 }); }
    SUBCASE("multilayer link") { network.addMultilayerLink({ 1, 1 }, { 2, 1 }, 1.0); }
    SUBCASE("link within a layer") { network.addMultilayerIntraLink(1, 1, 2, 1.0); }
    SUBCASE("link between layers") { network.addMultilayerInterLink({ 1, 1 }, 2, 1.0); }
    SUBCASE("meta data") { network.addMetaData(1, 1); }
    SUBCASE("the same file once more") { network.readInputData(path); }
    CHECK_FALSE(network.source().identity().known());
  }

  SUBCASE("a file that cannot be read")
  {
    CHECK_THROWS(network.readInputData(path + ".missing"));
    CHECK_FALSE(network.source().identity().known());
  }
}

TEST_CASE("Expanding the layers of a file and reading meta data leave the file as the source [fast][core]")
{
  const std::string path = infomap::test::repoPath("examples/networks/multilayer_intra.net");
  infomap::Network network;
  network.readInputData(path);
  network.postProcessInputData();
  REQUIRE(network.numLinks() > 0);
  CHECK(network.source().identity().path == path);

  const std::string metaDataPath = infomap::test::tempFilePath("source_meta.txt");
  {
    std::ofstream out(metaDataPath);
    out << "1 1\n2 2\n";
  }
  network.readMetaData(metaDataPath);
  std::remove(metaDataPath.c_str());
  CHECK(network.metaData().size() == 2);
  CHECK(network.source().identity().path == path);
}
