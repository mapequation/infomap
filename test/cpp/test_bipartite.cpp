#include "Infomap.h"
#include "TestUtils.h"
#include "config/Config.h"
#include "objective/BiasedMapEquation.h"
#include "objective/BipartiteMapEquation.h"
#include "search/tree/OptimizerFor.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// The bipartite map equation, --bipartite-map-equation, of Blöcker & Rosvall, "Mapping flows on
// bipartite networks", PRE 102, 052305 (2020).
//
// The search is private in InfomapBase; this TU is
// compiled with -fno-access-control (see CMakeLists.txt) to reach it.

namespace infomap {
namespace test {

namespace {

struct BipartiteNetwork {
  unsigned int startId = 0;
  std::vector<EdgeFixtureLink> links;
};

// Three groups of four communities, each with four nodes on the left and three on the right
BipartiteNetwork nestedCommunities()
{
  constexpr unsigned int numCommunities = 12;
  BipartiteNetwork network;
  network.startId = 4 * numCommunities;
  for (unsigned int left = 0; left < 4 * numCommunities; ++left) {
    for (unsigned int right = 0; right < 3 * numCommunities; ++right) {
      const unsigned int from = left / 4;
      const unsigned int to = right / 3;
      double weight = 0.0;
      if (from == to)
        weight = 10.0 + left % 3 + right % 2;
      else if (from / 4 == to / 4 && (left + right) % 3 == 0)
        weight = 1.0;
      else if ((left + right) % 17 == 0)
        weight = 0.2;
      if (weight > 0.0)
        network.links.push_back({ left, network.startId + right, weight });
    }
  }
  return network;
}

// The links of a file whose only section with links is *Bipartite
BipartiteNetwork readBipartiteNetwork(const std::string& path)
{
  BipartiteNetwork network;
  std::ifstream input(path);
  REQUIRE(input);
  bool atLinks = false;
  for (std::string line; std::getline(input, line);) {
    std::istringstream words(line);
    std::string heading;
    if (line[0] == '*') {
      words >> heading;
      atLinks = heading == "*Bipartite";
      words >> network.startId;
    } else if (atLinks) {
      EdgeFixtureLink link;
      if (words >> link.sourceId >> link.targetId) {
        if (!(words >> link.weight))
          link.weight = 1.0;
        network.links.push_back(link);
      }
    }
  }
  REQUIRE(!network.links.empty());
  return network;
}

void addTo(InfomapWrapper& im, const BipartiteNetwork& network)
{
  im.network().setBipartiteStartId(network.startId);
  for (const auto& link : network.links)
    im.addLink(link.sourceId, link.targetId, link.weight);
}

using Path = std::vector<unsigned int>;
using Paths = std::map<unsigned int, Path>;

// The modules that each node is in, from the top
Paths modulePaths(InfomapWrapper& im)
{
  Paths paths;
  for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& path = it.path();
    paths[it->physicalId] = Path(path.begin(), path.end() - 1);
  }
  return paths;
}

// The codelength straight from the paper: a walker takes each link in both directions, and each
// codebook is two, one for the steps to the left side and one for those to the right. Nothing in
// it is shared with src/objective.
double paperCodelength(const BipartiteNetwork& network, const Paths& paths, double flippingRate, double markovTime = 1.0)
{
  using Pair = std::array<double, 2>;
  const auto split = [&](unsigned int node, double rate) {
    const double right = (1.0 - flippingRate) * rate;
    const double wrong = flippingRate * rate;
    return node < network.startId ? Pair { right, wrong } : Pair { wrong, right };
  };
  const auto add = [](Pair& sum, const Pair& term) {
    sum[0] += term[0];
    sum[1] += term[1];
  };

  double totalWeight = 0.0;
  for (const auto& link : network.links)
    totalWeight += 2 * link.weight;

  std::map<unsigned int, double> visitRates;
  std::map<Path, Pair> enter;
  std::map<Path, Pair> exit;
  for (const auto& path : paths) {
    for (auto end = path.second.begin(); end != path.second.end();) {
      const Path module(path.second.begin(), ++end);
      enter[module];
      exit[module];
    }
  }
  const auto step = [&](unsigned int source, unsigned int target, double rate) {
    visitRates[target] += rate;
    const Pair coded = split(target, markovTime * rate);
    const Path& from = paths.at(source);
    const Path& to = paths.at(target);
    std::size_t numShared = 0;
    while (numShared < from.size() && numShared < to.size() && from[numShared] == to[numShared])
      ++numShared;
    for (std::size_t depth = numShared + 1; depth <= from.size(); ++depth)
      add(exit[Path(from.begin(), from.begin() + depth)], coded);
    for (std::size_t depth = numShared + 1; depth <= to.size(); ++depth)
      add(enter[Path(to.begin(), to.begin() + depth)], coded);
  };
  for (const auto& link : network.links) {
    step(link.sourceId, link.targetId, link.weight / totalWeight);
    step(link.targetId, link.sourceId, link.weight / totalWeight);
  }

  std::map<Path, std::vector<Pair>> codebooks;
  for (const auto& path : paths)
    codebooks[path.second].push_back(split(path.first, visitRates[path.first]));
  for (const auto& module : enter)
    codebooks[Path(module.first.begin(), module.first.end() - 1)].push_back(module.second);
  for (const auto& module : exit)
    codebooks[module.first].push_back(module.second);

  double codelength = 0.0;
  for (const auto& codebook : codebooks) {
    for (const int side : { 0, 1 }) {
      double use = 0.0;
      for (const Pair& codeword : codebook.second)
        use += codeword[side];
      for (const Pair& codeword : codebook.second) {
        if (codeword[side] > 0.0)
          codelength -= codeword[side] * std::log2(codeword[side] / use);
      }
    }
  }
  return codelength;
}

std::string flippingRate(double rate) { return "--bipartite-map-equation --node-type-flipping-rate " + std::to_string(rate); }

std::string errorOf(const std::string& flags)
{
  try {
    const Config config("input.net --silent --no-file-output " + flags, true);
  } catch (const std::runtime_error& e) {
    return e.what();
  }
  return "";
}

} // namespace

TEST_CASE("Bipartite: the codelength of a search is that of the paper's formula [fast][core][mapeq][bipartite]")
{
  const std::string plantAnt = repoPath("examples/notebooks/data/Fonseca-Ganade-weighted.net");
  for (const auto& network : { nestedCommunities(), readBipartiteNetwork(plantAnt) }) {
    for (const double rate : { 0.0, 0.1, 0.5, 0.8, 1.0 }) {
      for (const std::string flags : { "", "--two-level", "-F", "--markov-time 0.7", "--markov-time 2" }) {
        CAPTURE(rate);
        CAPTURE(flags);
        InfomapWrapper im(defaultFlags(flippingRate(rate) + " " + flags));
        addTo(im, network);
        im.run();
        checkRunSanity(im);
        const double markovTime = im.getConfig().markovTime;
        checkApproxCodelength(im.codelength(), paperCodelength(network, modulePaths(im), rate, markovTime));
        // The sum over the finished tree is the one the search kept
        checkApproxCodelength(im.m_search.tree().calcCodelengthOnTree(im.root(), true), im.codelength());
      }
    }
  }
}

TEST_CASE("Bipartite: the search finds nested communities [fast][core][mapeq][bipartite]")
{
  const auto network = nestedCommunities();
  for (const double rate : { 0.0, 0.2 }) {
    InfomapWrapper im(defaultFlags(flippingRate(rate)));
    addTo(im, network);
    im.run();
    CAPTURE(rate);
    CHECK(im.numTopModules() == 3);
    CHECK(im.numLevels() == 3);
    const auto paths = modulePaths(im);
    for (const auto& path : paths) {
      const unsigned int community = path.first < network.startId ? path.first / 4 : (path.first - network.startId) / 3;
      CHECK(path.second == paths.at(4 * community));
    }
  }
}

// Table I of the paper, in bits per step
TEST_CASE("Bipartite: the plant-ant network has the codelengths of the paper [fast][core][mapeq][bipartite]")
{
  const auto codelength = [](double rate) {
    InfomapWrapper im("--silent --seed 123 --num-trials 20 " + flippingRate(rate));
    im.readInputData(repoPath("examples/notebooks/data/Fonseca-Ganade-weighted.net"));
    im.run();
    return im.codelength();
  };
  CHECK(std::abs(codelength(0.5) - 2.24) < 0.01);
  // This search finds a slightly shorter one
  CHECK(codelength(0.0) < 1.06);
  CHECK(codelength(0.0) > 1.04);
}

TEST_CASE("Bipartite: full memory saves one bit per step in one module [fast][core][mapeq][bipartite]")
{
  const auto network = nestedCommunities();
  const auto oneLevelCodelength = [&](double rate) {
    InfomapWrapper im(defaultFlags(flippingRate(rate)));
    addTo(im, network);
    im.run();
    return im.getOneLevelCodelength();
  };
  const double withoutMemory = oneLevelCodelength(0.5);
  checkApproxCodelength(oneLevelCodelength(0.0), withoutMemory - 1.0);
  // Always to be wrong tells as much as always to be right
  checkApproxCodelength(oneLevelCodelength(1.0), withoutMemory - 1.0);
}

TEST_CASE("Bipartite: a flipping rate of one half is the map equation [fast][core][mapeq][bipartite]")
{
  const auto network = nestedCommunities();
  const auto run = [&](const std::string& flags) {
    auto im = std::make_unique<InfomapWrapper>(defaultFlags(flags));
    addTo(*im, network);
    im->run();
    return im;
  };
  const auto standard = run("--skip-adjust-bipartite-flow");
  const auto noMemory = run(flippingRate(0.5));
  checkApproxCodelength(noMemory->codelength(), standard->codelength());
  CHECK(canonicalPartition(noMemory->getModules()) == canonicalPartition(standard->getModules()));
  CHECK(dynamic_cast<OptimizerFor<BipartiteMapEquation>*>(noMemory->m_search.m_optimizer.get()) != nullptr);
}

TEST_CASE("Bipartite: only --bipartite-map-equation changes the map equation [fast][core][mapeq][bipartite]")
{
  const auto run = [](const std::string& flags) {
    auto im = std::make_unique<InfomapWrapper>(defaultFlags(flags));
    im->readInputData(repoPath("examples/networks/bipartite.net"));
    im->run();
    return im;
  };
  const auto standard = run("");
  const auto rateOnly = run("--node-type-flipping-rate 0.1");
  for (const auto* im : { standard.get(), rateOnly.get() })
    CHECK(dynamic_cast<OptimizerFor<BiasedMapEquation>*>(im->m_search.m_optimizer.get()) != nullptr);
  CHECK(rateOnly->codelength() == standard->codelength());

  // Full memory unless the rate says otherwise
  CHECK(run("--bipartite-map-equation")->codelength() == run(flippingRate(0.0))->codelength());
}

TEST_CASE("Bipartite: the parallel sweep and given partitions keep the codelength [fast][core][mapeq][bipartite]")
{
  const auto network = nestedCommunities();
  std::map<unsigned int, unsigned int> modules;
  for (unsigned int node = 0; node < network.startId * 7 / 4; ++node)
    modules[node] = node % 5;

  for (const std::string flags : { "--inner-parallelization", "--no-infomap", "--two-level --no-infomap", "" }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags(flippingRate(0.15) + " " + flags));
    addTo(im, network);
    setInitialPartition(im, modules);
    im.run();
    checkApproxCodelength(im.codelength(), paperCodelength(network, modulePaths(im), 0.15));
  }
}

TEST_CASE("Bipartite: an instance goes between kinds of networks [fast][core][mapeq][bipartite][lifecycle]")
{
  InfomapWrapper im(defaultFlags(flippingRate(0.0)));
  im.readInputData(repoPath("examples/networks/bipartite.net"), false);
  im.run();
  const double bipartite = im.codelength();
  checkApproxCodelength(bipartite, 0.5853569596, 1e-9);

  // Not bipartite, so the option does nothing
  im.readInputData(repoPath("examples/networks/twotriangles.net"), false);
  im.run();
  InfomapWrapper standard(defaultFlags());
  standard.readInputData(repoPath("examples/networks/twotriangles.net"));
  standard.run();
  CHECK(im.codelength() == standard.codelength());

  im.readInputData(repoPath("examples/networks/bipartite.net"), false);
  im.run();
  CHECK(im.codelength() == bipartite);
}

TEST_CASE("Bipartite: options that the node types do not go with are refused [fast][core][mapeq][bipartite][config]")
{
  for (const std::string flags : { "--directed", "--flow-model directed", "--flow-model undirdir", "--flow-model precomputed", "--meta-data meta.txt", "--recorded-teleportation", "--regularized" }) {
    CAPTURE(flags);
    CHECK(errorOf("--bipartite-map-equation " + flags).find("--bipartite-map-equation") == 0);
  }
  CHECK(errorOf("--bipartite-map-equation --flow-model undirected").empty());
  CHECK(!errorOf("--node-type-flipping-rate 1.1").empty());
  CHECK(!errorOf("--node-type-flipping-rate -0.1").empty());
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  CHECK(!errorOf("--bipartite-map-equation --lossy").empty());
#endif
}

TEST_CASE("Bipartite: the columnar search, which does not have the map equation, is refused [fast][core][mapeq][bipartite][config]")
{
  for (const std::string flags : { "--columnar", "--non-redundant" }) {
    CAPTURE(flags);
    CHECK(errorOf("--bipartite-map-equation " + flags).find("--bipartite-map-equation cannot be combined with --columnar or --non-redundant") == 0);
    CHECK(errorOf(flags).empty());
  }
}

TEST_CASE("Bipartite: settings made after the flags are checked too [fast][core][mapeq][bipartite][config]")
{
  InfomapWrapper im(defaultFlags(flippingRate(0.1)));
  im.readInputData(repoPath("examples/networks/bipartite.net"));
  im.setDirected(true);
  CHECK_THROWS_AS(im.run(), std::runtime_error);

  InfomapWrapper withMetaData(defaultFlags(flippingRate(0.1)));
  withMetaData.readInputData(repoPath("examples/networks/bipartite.net"));
  withMetaData.addMetaData(1, 1);
  CHECK_THROWS_AS(withMetaData.run(), std::runtime_error);

  InfomapWrapper columnar(defaultFlags(flippingRate(0.1)));
  columnar.readInputData(repoPath("examples/networks/bipartite.net"));
  columnar.getConfig().columnarSearch = true;
  CHECK_THROWS_AS(columnar.run(), std::runtime_error);
}

} // namespace test
} // namespace infomap
