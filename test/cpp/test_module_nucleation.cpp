#include "TestUtils.h"
#include "io/Config.h"

#if INFOMAP_FEATURE_MODULE_NUCLEATION

#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace infomap {
namespace test {

namespace {

using Links = std::vector<std::pair<unsigned int, unsigned int>>;

// Equal planted groups with `linksPerNode` links for every node, one link in ten or three
// links in ten of them between groups. Undirected links are stored once, directed links as
// drawn. Drawn from the raw output of std::mt19937, which is the same on every platform, so
// the test runs on the same network everywhere.
Links plantedGroupLinks(unsigned int numGroups, unsigned int groupSize, unsigned int linksBetweenGroupsInTen, double linksPerNode, bool directed = false)
{
  const unsigned int numNodes = numGroups * groupSize;
  const auto numLinks = static_cast<std::size_t>(numNodes * linksPerNode);
  std::mt19937 rng(1);
  std::set<std::pair<unsigned int, unsigned int>> links;
  while (links.size() < numLinks) {
    unsigned int source = rng() % numNodes;
    unsigned int target = 0;
    if (rng() % 10 < linksBetweenGroupsInTen) {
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

// Three groups of 1,000 nodes with three links in ten between groups: each group is too large
// and too sparse for the search to start it from pairs of nodes. The search without the move
// returns one module for both networks.
const unsigned int trapGroups = 3;
const unsigned int trapGroupSize = 1000;

// Mean degree 15
Links trapLinks()
{
  return plantedGroupLinks(trapGroups, trapGroupSize, 3, 7.5);
}

// Mean out-degree 10
Links directedTrapLinks()
{
  return plantedGroupLinks(trapGroups, trapGroupSize, 3, 10, true);
}

// Planted groups with at least nine nodes in ten in one module where they are the majority
unsigned int numAssembledGroups(const std::map<unsigned int, unsigned int>& modules, unsigned int numGroups, unsigned int groupSize)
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
  double oneLevelCodelength = 0.0;
  std::map<unsigned int, unsigned int> modules;
};

Outcome runOnLinks(const Links& links, const std::string& flags)
{
  InfomapWrapper im(defaultFlags(flags));
  for (const auto& link : links)
    im.addLink(link.first, link.second);
  im.run();
  Outcome outcome;
  outcome.codelength = im.codelength();
  outcome.oneLevelCodelength = im.getOneLevelCodelength();
  outcome.modules = im.getModules();
  return outcome;
}

// The codelength of equal planted groups as modules
double plantedCodelength(const Links& links, unsigned int numGroups, unsigned int groupSize, const std::string& flags)
{
  InfomapWrapper im(defaultFlags(flags + " --no-infomap"));
  for (const auto& link : links)
    im.addLink(link.first, link.second);
  std::vector<unsigned int> nodeIds;
  std::vector<unsigned int> moduleIds;
  for (unsigned int node = 0; node < numGroups * groupSize; ++node) {
    nodeIds.push_back(node);
    moduleIds.push_back(node / groupSize + 1);
  }
  im.setInitialPartition(nodeIds, moduleIds);
  im.run();
  return im.codelength();
}

} // namespace

TEST_CASE("Module nucleation: --nucleate-modules parses and is off by default [fast][core][nucleation]")
{
  CHECK_FALSE(Config("input.net --silent --no-file-output", true).nucleateModules);
  CHECK(Config("input.net --silent --no-file-output --nucleate-modules", true).nucleateModules);
}

TEST_CASE("Module nucleation: finds large sparse groups [fast][core][nucleation]")
{
  const auto links = trapLinks();

  for (const std::string levels : { "--two-level", "" }) {
    CAPTURE(levels);
    const auto without = runOnLinks(links, levels);
    const auto with = runOnLinks(links, levels + " --nucleate-modules");

    CHECK(numAssembledGroups(with.modules, trapGroups, trapGroupSize) == trapGroups);
    // The planted partition codes 0.37 bits shorter than one module
    CHECK(with.codelength < with.oneLevelCodelength - 0.3);
    CHECK(with.codelength <= without.codelength);
  }
}

TEST_CASE("Module nucleation: finds large sparse groups with directed links [fast][core][nucleation]")
{
  const auto links = directedTrapLinks();

  const auto without = runOnLinks(links, "--two-level --directed");
  const auto with = runOnLinks(links, "--two-level --directed --nucleate-modules");

  CHECK(numAssembledGroups(with.modules, trapGroups, trapGroupSize) == trapGroups);
  // The planted partition codes 0.38 bits shorter than one module
  CHECK(with.codelength < with.oneLevelCodelength - 0.3);
  CHECK(with.codelength <= without.codelength);
}

TEST_CASE("Module nucleation: starts modules at later merge levels too [fast][core][nucleation]")
{
  // Four groups of 1,000 nodes with mean degree 10 and one link in ten between groups. The
  // nuclei of the first merge level do not grow into all four groups: the search then ends
  // 0.06 bits above the planted groups with one group in pieces. The pieces are started as
  // one module at the next merge level.
  const unsigned int numGroups = 4;
  const unsigned int groupSize = 1000;
  const auto links = plantedGroupLinks(numGroups, groupSize, 1, 5);
  const double planted = plantedCodelength(links, numGroups, groupSize, "--two-level");

  for (const std::string levels : { "--two-level", "" }) {
    CAPTURE(levels);
    const auto with = runOnLinks(links, levels + " --nucleate-modules");

    CHECK(numAssembledGroups(with.modules, numGroups, groupSize) == numGroups);
    // It can end below the planted groups, since a few nodes with one or two links code
    // shorter outside their group
    CHECK(with.codelength < planted + 0.01);
  }
}

TEST_CASE("Module nucleation: leaves a search that compresses well as it is [fast][core][nucleation]")
{
  // Twenty groups of 150 nodes with mean degree 10 and two links in ten between groups: the
  // first merge level already shortens the code by more than a tenth, so the move does not
  // run. Run all the same, it ends in another partition of this network.
  const unsigned int numGroups = 20;
  const unsigned int groupSize = 150;
  const auto links = plantedGroupLinks(numGroups, groupSize, 2, 5);

  const auto without = runOnLinks(links, "--two-level");
  const auto with = runOnLinks(links, "--two-level --nucleate-modules");

  CHECK(with.codelength == without.codelength);
  CHECK(with.modules == without.modules);
  CHECK(numAssembledGroups(with.modules, numGroups, groupSize) == numGroups);
}

TEST_CASE("Module nucleation: is ignored for a memory network [fast][core][nucleation]")
{
  // The trap as a state network with one state node per physical node. The state ids differ
  // from the physical ids, which makes it a memory network to the search.
  const auto links = trapLinks();
  const unsigned int stateIdOffset = 10000;
  auto run = [&](const std::string& flags, std::string* log = nullptr) {
    std::ostringstream captured;
    Outcome outcome;
    {
      ScopedLogCapture capture(captured);
      // Not defaultFlags: it carries --silent, which mutes the warning under test.
      InfomapWrapper im("--seed 123 --num-trials 1 --no-file-output " + flags);
      for (unsigned int node = 0; node < trapGroups * trapGroupSize; ++node)
        im.addStateNode(node + stateIdOffset, node);
      for (const auto& link : links)
        im.addLink(link.first + stateIdOffset, link.second + stateIdOffset);
      im.run();
      outcome.codelength = im.codelength();
      outcome.modules = im.getModules(1, true);
    }
    if (log != nullptr)
      *log = captured.str();
    return outcome;
  };

  const std::string warning = "--nucleate-modules has no effect on this run";
  std::string logWithout;
  std::string logWith;
  const auto without = run("--two-level", &logWithout);
  const auto with = run("--two-level --nucleate-modules", &logWith);

  CHECK(with.codelength == without.codelength);
  CHECK(with.modules == without.modules);
  // An option that is given and not applied says so
  CHECK(logWith.find(warning) != std::string::npos);
  CHECK(logWithout.find(warning) == std::string::npos);
}

} // namespace test
} // namespace infomap

#endif // INFOMAP_FEATURE_MODULE_NUCLEATION
