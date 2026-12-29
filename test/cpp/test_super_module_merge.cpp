#include "TestUtils.h"

#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace infomap {
namespace test {

namespace {

using Links = std::vector<std::pair<unsigned int, unsigned int>>;

// Six planted groups of 800 nodes, with one link in ten between groups. The groups are clear,
// but sparse: with ten links per node the search builds each of them from many small pieces,
// and stops with some groups still in pieces, since no piece gains by joining one other piece.
const unsigned int numGroups = 6;
const unsigned int groupSize = 800;
const unsigned int numNodes = numGroups * groupSize;

// `linksPerNode` links for every node. Undirected links are stored once, directed links as
// drawn. Drawn from the raw output of std::mt19937, which is the same on every platform, so
// the test runs on the same network everywhere.
Links plantedGroupLinks(double linksPerNode, bool directed = false)
{
  const auto numLinks = static_cast<std::size_t>(numNodes * linksPerNode);
  std::mt19937 rng(1);
  std::set<std::pair<unsigned int, unsigned int>> links;
  while (links.size() < numLinks) {
    unsigned int source = rng() % numNodes;
    unsigned int target = 0;
    if (rng() % 10 < 1) {
      target = rng() % numNodes;
      if (target / groupSize == source / groupSize)
        continue;
    } else {
      target = (source / groupSize) * groupSize + rng() % groupSize;
    }
    if (source == target)
      continue;
    if (!directed && source > target)
      std::swap(source, target);
    links.emplace(source, target);
  }
  return { links.begin(), links.end() };
}

// Mean degree 10
Links undirectedLinks()
{
  return plantedGroupLinks(5);
}

// Mean out-degree 6
Links directedLinks()
{
  return plantedGroupLinks(6, true);
}

// Planted groups with at least nine nodes in ten in one module where they are the majority
unsigned int numAssembledGroups(const std::map<unsigned int, unsigned int>& modules)
{
  std::map<unsigned int, std::vector<unsigned int>> groupCountsPerModule;
  for (const auto& nodeModule : modules) {
    auto& counts = groupCountsPerModule[nodeModule.second];
    counts.resize(numGroups, 0);
    ++counts[nodeModule.first / groupSize];
  }
  std::vector<bool> assembled(numGroups, false);
  for (const auto& moduleCounts : groupCountsPerModule) {
    const auto& counts = moduleCounts.second;
    const auto largest = std::max_element(counts.begin(), counts.end());
    unsigned int moduleSize = 0;
    for (unsigned int count : counts)
      moduleSize += count;
    if (10 * *largest >= 9 * groupSize && 2 * *largest > moduleSize)
      assembled[largest - counts.begin()] = true;
  }
  return static_cast<unsigned int>(std::count(assembled.begin(), assembled.end(), true));
}

struct Outcome {
  double codelength = 0.0;
  unsigned int numTopModules = 0;
  std::map<unsigned int, unsigned int> modules;
};

enum class Input { Nodes,
                   States };

// With Input::States every node is the one state of its physical node: the same network,
// searched with the objective for higher-order networks.
Outcome runOnLinks(const Links& links, const std::string& flags, Input input = Input::Nodes, const std::map<unsigned int, unsigned int>* partition = nullptr)
{
  InfomapWrapper im(defaultFlags(flags));
  if (input == Input::States) {
    for (unsigned int node = 0; node < numNodes; ++node)
      im.addStateNode(node, node);
  }
  for (const auto& link : links)
    im.addLink(link.first, link.second);
  if (partition != nullptr) {
    std::vector<unsigned int> nodeIds;
    std::vector<unsigned int> moduleIds;
    for (const auto& nodeModule : *partition) {
      nodeIds.push_back(nodeModule.first);
      moduleIds.push_back(nodeModule.second);
    }
    im.setInitialPartition(nodeIds, moduleIds);
  }
  im.run();
  Outcome outcome;
  outcome.codelength = im.codelength();
  outcome.numTopModules = im.numTopModules();
  outcome.modules = im.getModules(1, input == Input::States);
  return outcome;
}

// The codelength of the planted groups as modules
double plantedCodelength(const Links& links, const std::string& flags, Input input = Input::Nodes)
{
  std::map<unsigned int, unsigned int> planted;
  for (unsigned int node = 0; node < numNodes; ++node)
    planted[node] = node / groupSize + 1;
  return runOnLinks(links, flags + " --no-infomap", input, &planted).codelength;
}

// The search ends within this many bits of the planted groups. It can end below them, since
// a few nodes with one or two links code shorter outside their group. Without the merge it
// ends 0.07 bits or more above them on these networks.
const double plantedMargin = 0.01;

} // namespace

TEST_CASE("Super-module merge: the two-level search puts the pieces of sparse groups together [fast][core][partition]")
{
  const auto links = undirectedLinks();
  const double planted = plantedCodelength(links, "--two-level");

  const auto outcome = runOnLinks(links, "--two-level");

  CHECK(numAssembledGroups(outcome.modules) == numGroups);
  CHECK(outcome.codelength < planted + plantedMargin);
}

TEST_CASE("Super-module merge: the multilevel search starts from the merged modules [fast][core][partition]")
{
  const auto links = undirectedLinks();
  const double planted = plantedCodelength(links, "--two-level");

  const auto outcome = runOnLinks(links, "");

  CHECK(numAssembledGroups(outcome.modules) == numGroups);
  CHECK(outcome.codelength < planted + plantedMargin);
}

TEST_CASE("Super-module merge: puts the pieces of sparse groups together with directed links [fast][core][partition]")
{
  const auto links = directedLinks();
  const double planted = plantedCodelength(links, "--two-level --directed");

  const auto outcome = runOnLinks(links, "--two-level --directed");

  CHECK(numAssembledGroups(outcome.modules) == numGroups);
  CHECK(outcome.codelength < planted + plantedMargin);
}

TEST_CASE("Super-module merge: puts the pieces of sparse groups together in a state network [fast][core][partition]")
{
  const auto links = undirectedLinks();
  const double planted = plantedCodelength(links, "--two-level", Input::States);

  const auto outcome = runOnLinks(links, "--two-level", Input::States);

  CHECK(numAssembledGroups(outcome.modules) == numGroups);
  CHECK(outcome.codelength < planted + plantedMargin);
  // One state per physical node codes like the network without states
  CHECK(planted == doctest::Approx(plantedCodelength(links, "--two-level")).epsilon(1e-9));
}

TEST_CASE("Super-module merge: the search reports the codelength of the modules it returns [fast][core][partition]")
{
  const auto links = undirectedLinks();

  for (const std::string flags : { "--two-level", "--two-level --directed" }) {
    CAPTURE(flags);
    const auto outcome = runOnLinks(links, flags);
    const auto rescored = runOnLinks(links, flags + " --no-infomap", Input::Nodes, &outcome.modules);

    CHECK(rescored.numTopModules == outcome.numTopModules);
    CHECK(rescored.codelength == doctest::Approx(outcome.codelength).epsilon(1e-9));
  }
}

TEST_CASE("Super-module merge: a merge must gain what a tune iteration must gain [fast][core][partition]")
{
  // The merge shortens the code by 0.7 percent of the one-module codelength. With the
  // threshold for a tune iteration above that, some searches end with groups in pieces. Others
  // build the groups without the merge, and which ones depends on the standard library (#342).
  const auto links = undirectedLinks();
  const double planted = plantedCodelength(links, "--two-level");

  unsigned int numInPieces = 0;
  for (unsigned int seed = 1; seed <= 6; ++seed) {
    CAPTURE(seed);
    const auto flags = "--two-level --seed " + std::to_string(seed) + " --tune-iteration-relative-threshold ";
    const auto pieces = runOnLinks(links, flags + "0.02");
    if (numAssembledGroups(pieces.modules) == numGroups)
      continue;
    ++numInPieces;
    CHECK(pieces.codelength > planted + plantedMargin);

    const auto merged = runOnLinks(links, flags + "0.004");
    CHECK(numAssembledGroups(merged.modules) == numGroups);
    CHECK(merged.codelength < planted + plantedMargin);
  }
  CHECK(numInPieces > 0);
}

TEST_CASE("Super-module merge: puts the pieces together among modules without links to other modules [fast][core][partition]")
{
  // A two-level search leaves the modules without links to other modules out of its search
  // for super modules. Here they are pairs of nodes linked only to each other, with node
  // ids spread among the ids of the planted groups: node n of the groups has id 2n, and
  // the pairs have odd ids. Without the merge the search ends with one group in pieces
  // on this network too.
  const unsigned int numPairs = 400;
  const auto pairNodes = [](unsigned int pair) {
    return std::make_pair(16 * pair + 1, 16 * pair + 9);
  };
  Links links;
  for (const auto& link : undirectedLinks())
    links.emplace_back(2 * link.first, 2 * link.second);
  std::map<unsigned int, unsigned int> planted;
  for (unsigned int node = 0; node < numNodes; ++node)
    planted[2 * node] = node / groupSize + 1;
  for (unsigned int pair = 0; pair < numPairs; ++pair) {
    links.push_back(pairNodes(pair));
    planted[pairNodes(pair).first] = numGroups + 1 + pair;
    planted[pairNodes(pair).second] = numGroups + 1 + pair;
  }
  const double plantedWithPairs = runOnLinks(links, "--two-level --no-infomap", Input::Nodes, &planted).codelength;

  const auto outcome = runOnLinks(links, "--two-level");

  std::map<unsigned int, unsigned int> groupModules;
  std::map<unsigned int, unsigned int> moduleSizes;
  for (const auto& nodeModule : outcome.modules) {
    ++moduleSizes[nodeModule.second];
    if (nodeModule.first % 2 == 0)
      groupModules[nodeModule.first / 2] = nodeModule.second;
  }
  unsigned int numPairsAlone = 0;
  for (unsigned int pair = 0; pair < numPairs; ++pair) {
    const unsigned int module = outcome.modules.at(pairNodes(pair).first);
    if (outcome.modules.at(pairNodes(pair).second) == module && moduleSizes[module] == 2)
      ++numPairsAlone;
  }
  CHECK(numAssembledGroups(groupModules) == numGroups);
  CHECK(numPairsAlone == numPairs);
  CHECK(outcome.codelength < plantedWithPairs + plantedMargin);
}

TEST_CASE("Super-module merge: puts the pieces together in a multilayer network with its links in factored form [fast][core][partition]")
{
  // The planted groups in two layers, each with every other link of a network of mean
  // degree 14, joined by relaxing to the other layer of the node. The leaf nodes store no
  // edges here, and the modules that the merge searches have the edges that the leaf
  // nodes give when asked. Without the merge the search ends with hundreds of modules.
  InfomapWrapper im(defaultFlags("--two-level"));
  unsigned int layer = 1;
  for (const auto& link : plantedGroupLinks(7)) {
    im.addMultilayerIntraLink(layer, link.first, link.second, 1.0);
    layer = 3 - layer;
  }
  im.run();
  REQUIRE(im.search().tree().haveVirtualLeafEdges());

  // The module of each node in each layer
  std::map<unsigned int, std::map<unsigned int, unsigned int>> layerModules;
  unsigned int moduleIndex = 0;
  for (auto& module : im.root()) {
    for (auto& leaf : module)
      layerModules[leaf.layerId][leaf.physicalId] = moduleIndex;
    ++moduleIndex;
  }
  REQUIRE(layerModules.size() == 2);
  for (const auto& modules : layerModules) {
    CAPTURE(modules.first);
    CHECK(numAssembledGroups(modules.second) == numGroups);
  }
}

TEST_CASE("Super-module merge: three of ninetriangles' triangles code shorter as one module [fast][core][partition]")
{
  // Nine triangles in three groups of three. No triangle gains by joining one other
  // triangle, so the search without tuning ends at the nine triangles. The three
  // triangles of one group as one module code 0.02 bits shorter; with one group merged,
  // the other two code shorter as they are.
  const auto run = [](const std::string& flags) {
    InfomapWrapper im(defaultFlags("--two-level " + flags));
    im.readInputData(repoPath("examples/networks/ninetriangles.net"));
    im.run();
    Outcome outcome;
    outcome.codelength = im.codelength();
    outcome.numTopModules = im.numTopModules();
    return outcome;
  };

  const auto triangles = run("--tune-iteration-limit 1");
  const auto merged = run("");

  CHECK(triangles.numTopModules == 9);
  CHECK(triangles.codelength == doctest::Approx(3.517754809).epsilon(1e-8));
  CHECK(merged.numTopModules == 7);
  CHECK(merged.codelength == doctest::Approx(3.496483926).epsilon(1e-8));
}

} // namespace test
} // namespace infomap
