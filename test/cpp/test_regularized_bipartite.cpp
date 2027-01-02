// --regularized on bipartite networks, compared with a walk on the network with the prior links
// written out, as Smiljanić et al. (2021) define it: Eq. 10 with Eq. 11 for the strength between two
// nodes, and Eq. 13 for the weight. Nothing here is shared with src/flow or src/objective.

#include "vendor/doctest.h"

#include "Infomap.h"
#include "utils/InfomapError.h"

#include "TestUtils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

using infomap::InfomapWrapper;
using infomap::test::defaultFlags;
using infomap::test::EdgeFixtureLink;

struct BipartiteNetwork {
  unsigned int numPrimary = 0;
  unsigned int numFeatures = 0;
  bool isDirected = false;
  std::vector<EdgeFixtureLink> links; // Between nodes numbered from 0, the primary ones first

  unsigned int numNodes() const { return numPrimary + numFeatures; }
  bool isFeature(unsigned int node) const { return node >= numPrimary; }
};

// Groups of nodes with most links inside. The last node of each side has no links.
BipartiteNetwork groupedNetwork(unsigned int seed, bool isDirected, unsigned int numPrimary = 13, unsigned int numFeatures = 9)
{
  std::mt19937 random(seed);
  const auto draw = [&random](unsigned int n) { return static_cast<unsigned int>(random() % n); };
  BipartiteNetwork network;
  network.numPrimary = numPrimary;
  network.numFeatures = numFeatures;
  network.isDirected = isDirected;
  const auto add = [&](unsigned int source, unsigned int target) { network.links.push_back({ source, target, 0.5 * (1 + draw(6)) }); };
  for (unsigned int i = 0; i + 1 < numPrimary; ++i) {
    for (unsigned int j = 0; j + 1 < numFeatures; ++j) {
      const unsigned int percent = i % 3 == j % 3 ? 80 : 8;
      if (draw(100) < percent)
        add(i, numPrimary + j);
      if (isDirected && draw(100) < percent / 2)
        add(numPrimary + j, i);
    }
  }
  return network;
}

std::unique_ptr<InfomapWrapper> makeInfomap(const BipartiteNetwork& network, const std::string& flags)
{
  auto im = std::make_unique<InfomapWrapper>(defaultFlags("--regularized " + flags + (network.isDirected ? " --directed" : "")));
  im->network().setBipartiteStartId(network.numPrimary);
  for (unsigned int i = 0; i < network.numNodes(); ++i)
    im->addNode(i);
  for (const auto& link : network.links)
    im->addLink(link.sourceId, link.targetId, link.weight);
  return im;
}

using Matrix = std::vector<std::vector<double>>;

// The weight of the links and of the prior between each pair of nodes
Matrix weightsWithPrior(const BipartiteNetwork& network, double strength)
{
  const unsigned int n = network.numNodes();
  Matrix weights(n, std::vector<double>(n, 0.0));
  std::vector<double> out(n), in(n), numOut(n), numIn(n);
  double sumWeight = 0.0, numSteps = 0.0;
  const auto add = [&](unsigned int source, unsigned int target, double weight) {
    weights[source][target] += weight;
    out[source] += weight;
    in[target] += weight;
    ++numOut[source];
    ++numIn[target];
    sumWeight += weight;
    ++numSteps;
  };
  for (const auto& link : network.links) {
    add(link.sourceId, link.targetId, link.weight);
    if (!network.isDirected)
      add(link.targetId, link.sourceId, link.weight);
  }
  // The paper leaves the mean weight of a node without links open. It is the smallest one here.
  const auto means = [n](const std::vector<double>& sums, const std::vector<double>& counts) {
    double smallest = 1e300;
    for (unsigned int i = 0; i < n; ++i)
      smallest = counts[i] > 0 ? std::min(smallest, sums[i] / counts[i]) : smallest;
    std::vector<double> means(n, smallest);
    for (unsigned int i = 0; i < n; ++i)
      means[i] = counts[i] > 0 ? sums[i] / counts[i] : smallest;
    return means;
  };
  const auto meanOut = means(out, numOut);
  const auto meanIn = means(in, numIn);
  const double connectivity = std::log(n) / std::min(network.numPrimary, network.numFeatures);
  for (unsigned int i = 0; i < n; ++i) {
    for (unsigned int j = 0; j < n; ++j) {
      if (network.isFeature(i) != network.isFeature(j))
        weights[i][j] += strength * connectivity * numSteps / sumWeight * meanOut[i] * meanIn[j];
    }
  }
  return weights;
}

// How often the walker visits each node and takes each step
struct Walk {
  std::vector<double> visits;
  Matrix steps;
};

Walk walkOn(const Matrix& weights)
{
  const std::size_t n = weights.size();
  Matrix probabilities = weights;
  for (auto& row : probabilities) {
    double sum = 0.0;
    for (const double weight : row)
      sum += weight;
    for (double& weight : row)
      weight /= sum;
  }
  // Stay half of the time, or the walk would go back and forth between the sides
  std::vector<double> visits(n, 1.0 / n);
  for (double change = 1.0; change > 1e-14;) {
    std::vector<double> next(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
      next[i] += visits[i] / 2;
      for (std::size_t j = 0; j < n; ++j)
        next[j] += visits[i] * probabilities[i][j] / 2;
    }
    change = 0.0;
    for (std::size_t i = 0; i < n; ++i)
      change += std::abs(next[i] - visits[i]);
    visits = next;
  }
  for (std::size_t i = 0; i < n; ++i) {
    for (double& step : probabilities[i])
      step *= visits[i];
  }
  return { visits, probabilities };
}

// What is coded: a step between the primary nodes is two on the network, so that the rates are
// twice as high, and the visits to the features on the way have no codeword
Walk codedWalk(const BipartiteNetwork& network, double strength, bool codeFeatures)
{
  Walk walk = walkOn(weightsWithPrior(network, strength));
  if (codeFeatures)
    return walk;
  for (unsigned int i = 0; i < network.numNodes(); ++i) {
    walk.visits[i] *= network.isFeature(i) ? 0 : 2;
    for (double& step : walk.steps[i])
      step *= 2;
  }
  return walk;
}

using Path = std::vector<unsigned int>;

double codelengthOf(const Walk& walk, const std::vector<Path>& modules)
{
  std::map<Path, double> enter;
  std::map<Path, double> exit;
  for (const Path& path : modules) {
    for (std::size_t depth = 1; depth <= path.size(); ++depth) {
      enter[Path(path.begin(), path.begin() + depth)];
      exit[Path(path.begin(), path.begin() + depth)];
    }
  }
  for (std::size_t i = 0; i < modules.size(); ++i) {
    for (std::size_t j = 0; j < modules.size(); ++j) {
      const Path& from = modules[i];
      const Path& to = modules[j];
      std::size_t numShared = 0;
      while (numShared < from.size() && numShared < to.size() && from[numShared] == to[numShared])
        ++numShared;
      for (std::size_t depth = numShared + 1; depth <= from.size(); ++depth)
        exit[Path(from.begin(), from.begin() + depth)] += walk.steps[i][j];
      for (std::size_t depth = numShared + 1; depth <= to.size(); ++depth)
        enter[Path(to.begin(), to.begin() + depth)] += walk.steps[i][j];
    }
  }
  std::map<Path, std::vector<double>> codebooks;
  for (std::size_t i = 0; i < modules.size(); ++i)
    codebooks[modules[i]].push_back(walk.visits[i]);
  for (const auto& module : enter)
    codebooks[Path(module.first.begin(), module.first.end() - 1)].push_back(module.second);
  for (const auto& module : exit)
    codebooks[module.first].push_back(module.second);

  double codelength = 0.0;
  for (const auto& codebook : codebooks) {
    double use = 0.0;
    for (const double rate : codebook.second)
      use += rate;
    for (const double rate : codebook.second)
      codelength -= rate > 0 ? rate * std::log2(rate / use) : 0;
  }
  return codelength;
}

// The modules that each node is in, from the top
std::vector<Path> modulesOf(InfomapWrapper& im, const BipartiteNetwork& network)
{
  std::vector<Path> modules(network.numNodes());
  for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& path = it.path();
    modules[it->physicalId] = Path(path.begin(), path.end() - 1);
  }
  return modules;
}

void checkFlow(InfomapWrapper& im, const Walk& walk)
{
  for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
    const unsigned int node = it->physicalId;
    double enter = 0.0;
    double exit = 0.0;
    for (std::size_t other = 0; other < walk.visits.size(); ++other) {
      enter += walk.steps[other][node];
      exit += walk.steps[node][other];
    }
    CAPTURE(node);
    CHECK(it->data.flow == doctest::Approx(walk.visits[node]).epsilon(1e-9));
    CHECK(it->data.enterFlow == doctest::Approx(enter).epsilon(1e-9));
    CHECK(it->data.exitFlow == doctest::Approx(exit).epsilon(1e-9));
  }
}

} // namespace

TEST_CASE("Regularized bipartite: the flow and the code of a partition follow the prior links between the sides [fast][core][flow][bipartite]")
{
  for (const bool isDirected : { false, true }) {
    for (const bool codeFeatures : { false, true }) {
      for (const double strength : { 1.0, 0.05 }) {
        const auto network = groupedNetwork(isDirected ? 5 : 3, isDirected);
        const Walk walk = codedWalk(network, strength, codeFeatures);
        const std::string flags = "--two-level --regularization-strength " + std::to_string(strength) + (codeFeatures ? " --skip-adjust-bipartite-flow" : "");
        CAPTURE(isDirected);
        CAPTURE(flags);
        for (unsigned int numModules = 1; numModules <= 6; ++numModules) {
          CAPTURE(numModules);
          std::map<unsigned int, unsigned int> partition;
          std::mt19937 random(numModules);
          for (unsigned int i = 0; i < network.numNodes(); ++i)
            partition[i] = i < numModules ? i : random() % numModules;
          auto im = makeInfomap(network, flags + " --no-infomap");
          infomap::test::setInitialPartition(*im, partition);
          im->run();
          REQUIRE(im->numTopModules() == numModules);
          checkFlow(*im, walk);
          CHECK(im->codelength() == doctest::Approx(codelengthOf(walk, modulesOf(*im, network))).epsilon(1e-9));
        }
      }
    }
  }
}

TEST_CASE("Regularized bipartite: both searches minimize the code that the prior links give [fast][core][flow][bipartite]")
{
  for (const std::string engine : { "", "--columnar " }) {
    unsigned int numWithStructure = 0;
    for (const std::string levels : { "", "--two-level " }) {
      for (const bool isDirected : { false, true }) {
        for (unsigned int seed = 1; seed <= 4; ++seed) {
          const auto network = groupedNetwork(seed, isDirected, 40, 31);
          const Walk walk = codedWalk(network, 0.002, false);
          const std::string flags = engine + levels + "--regularization-strength 0.002";
          CAPTURE(isDirected);
          CAPTURE(seed);
          CAPTURE(flags);
          auto im = makeInfomap(network, flags);
          im->run();
          CHECK(im->codelength() == doctest::Approx(codelengthOf(walk, modulesOf(*im, network))).epsilon(1e-9));
          CHECK(im->codelength() <= codelengthOf(walk, std::vector<Path>(network.numNodes(), { 0 })) + 1e-9);
          numWithStructure += im->numTopModules() > 1 ? 1 : 0;
        }
      }
    }
    CHECK(numWithStructure > 0);
  }
}

TEST_CASE("Regularized bipartite: a search from a given partition only makes the code shorter [fast][core][flow][bipartite]")
{
  for (const bool isDirected : { false, true }) {
    const auto network = groupedNetwork(2, isDirected, 40, 31);
    const Walk walk = codedWalk(network, 0.02, false);
    std::map<unsigned int, unsigned int> partition;
    for (unsigned int i = 0; i < network.numNodes(); ++i)
      partition[i] = (network.isFeature(i) ? i - network.numPrimary : i) % 3;
    std::vector<Path> groups;
    for (const auto& nodeAndModule : partition)
      groups.push_back({ nodeAndModule.second });
    CAPTURE(isDirected);
    auto im = makeInfomap(network, "--two-level --regularization-strength 0.02");
    infomap::test::setInitialPartition(*im, partition);
    im->run();
    CHECK(im->codelength() == doctest::Approx(codelengthOf(walk, modulesOf(*im, network))).epsilon(1e-9));
    CHECK(im->codelength() <= codelengthOf(walk, groups) + 1e-9);
  }
}

TEST_CASE("Regularized bipartite: a tree with modules of modules is priced as the prior links give [fast][core][flow][bipartite]")
{
  const std::string treeFile = infomap::test::tempFilePath("regularized_bipartite.tree");
  for (const bool isDirected : { false, true }) {
    const auto network = groupedNetwork(4, isDirected);
    const Walk walk = codedWalk(network, 0.05, false);
    {
      std::ofstream tree(treeFile);
      std::map<Path, unsigned int> numInModule;
      for (unsigned int i = 0; i < network.numNodes(); ++i) {
        const Path module { i % 2, i % 5 / 2 };
        tree << module[0] + 1 << ':' << module[1] + 1 << ':' << ++numInModule[module] << " 0 \"" << i << "\" " << i << '\n';
      }
    }
    auto im = makeInfomap(network, "--regularization-strength 0.05 --no-infomap --cluster-data " + treeFile);
    im->run();
    std::remove(treeFile.c_str());
    CAPTURE(isDirected);
    REQUIRE(im->numLevels() == 3);
    CHECK(im->codelength() == doctest::Approx(codelengthOf(walk, modulesOf(*im, network))).epsilon(1e-9));
  }
}

TEST_CASE("Regularized bipartite: the search keeps to a preferred number of modules [fast][core][bipartite]")
{
  auto im = makeInfomap(groupedNetwork(1, false, 40, 31), "--two-level --regularization-strength 0.02 --preferred-number-of-modules 2");
  im->run();
  CHECK(im->numTopModules() == 2);
}

TEST_CASE("Regularized bipartite: meta data is refused by the objective that cannot follow the teleportation [fast][core][bipartite]")
{
  const auto runWith = [](const std::string& engine) {
    auto im = makeInfomap(groupedNetwork(1, false), engine);
    for (unsigned int i = 0; i < 22; ++i)
      im->addMetaData(i, static_cast<int>(i % 2));
    im->run();
  };
  CHECK_THROWS_WITH_AS(runWith(""), doctest::Contains("does not support meta data"), infomap::InfomapError);
  CHECK_NOTHROW(runWith("--columnar"));
}
