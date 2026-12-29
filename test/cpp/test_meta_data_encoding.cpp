#include "TestUtils.h"
#include "config/Config.h"

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "flow/MetaDataEncodingFlow.h"
#include "objective/MetaDataEncodingMapEquation.h"

#include <cmath>
#include <string>
#include <vector>

namespace infomap {
namespace test {

namespace {

Config encodingConfig(const std::string& extraFlags)
{
  return Config("input.net --silent --no-file-output --meta-data-encoding " + extraFlags, true);
}

// A ring of cliques, each joined to the next by one link. The class of a node is set by
// its place in the clique, so every clique holds every class and no link pattern tells the
// classes apart.
void addRingOfCliques(InfomapWrapper& im, unsigned int numCliques, unsigned int cliqueSize, unsigned int numClasses)
{
  for (unsigned int clique = 0; clique < numCliques; ++clique) {
    const unsigned int first = clique * cliqueSize;
    for (unsigned int i = 0; i < cliqueSize; ++i) {
      for (unsigned int j = i + 1; j < cliqueSize; ++j)
        im.addLink(first + i, first + j);
    }
    im.addLink(first + cliqueSize - 1, ((clique + 1) % numCliques) * cliqueSize);
  }
  for (unsigned int node = 0; node < numCliques * cliqueSize; ++node)
    im.addMetaData(node, static_cast<int>((node % cliqueSize) % numClasses));
}

std::vector<unsigned int> oneModule(unsigned int numNodes)
{
  return std::vector<unsigned int>(numNodes, 0);
}

std::vector<unsigned int> cliqueModules(unsigned int numNodes, unsigned int cliqueSize)
{
  std::vector<unsigned int> modules(numNodes);
  for (unsigned int node = 0; node < numNodes; ++node)
    modules[node] = node / cliqueSize;
  return modules;
}

std::vector<unsigned int> classModules(unsigned int numNodes, unsigned int cliqueSize, unsigned int numClasses)
{
  std::vector<unsigned int> modules(numNodes);
  for (unsigned int node = 0; node < numNodes; ++node)
    modules[node] = (node % cliqueSize) % numClasses;
  return modules;
}

// One class in one clique
std::vector<unsigned int> cliqueClassModules(unsigned int numNodes, unsigned int cliqueSize, unsigned int numClasses)
{
  std::vector<unsigned int> modules(numNodes);
  for (unsigned int node = 0; node < numNodes; ++node)
    modules[node] = (node / cliqueSize) * numClasses + (node % cliqueSize) % numClasses;
  return modules;
}

// The modules of a finished run, by node id
std::vector<unsigned int> foundModules(InfomapWrapper& im)
{
  std::vector<unsigned int> modules;
  for (const auto& nodeModule : im.getModules())
    modules.push_back(nodeModule.second);
  return modules;
}

const char* const longWalks = "--meta-data-encoding --meta-data-encoding-prob 0.1 --meta-data-encoding-ratio 100";
const char* const shortWalks = "--meta-data-encoding --meta-data-encoding-prob 1 --meta-data-encoding-ratio 10";

} // namespace

TEST_CASE("Metadata encoding: the flag parses, sets its defaults and implies two-level [fast][core][meta-data-encoding]")
{
  const auto conf = encodingConfig("");
  CHECK(conf.metaDataEncoding);
  CHECK(conf.twoLevel);
  CHECK(conf.metaDataEncodingProb == doctest::Approx(1.0));
  CHECK(conf.metaDataEncodingRatio == doctest::Approx(2.0));
  CHECK(conf.metaDataEncodingTolerance == doctest::Approx(1e-3));
  CHECK_FALSE(conf.metaDataEncodingNoClassMoves);

  const auto set = encodingConfig("--meta-data-encoding-prob 0.5 --meta-data-encoding-ratio 20 --meta-data-encoding-tolerance 0.01 --meta-data-encoding-no-class-moves");
  CHECK(set.metaDataEncodingProb == doctest::Approx(0.5));
  CHECK(set.metaDataEncodingRatio == doctest::Approx(20.0));
  CHECK(set.metaDataEncodingTolerance == doctest::Approx(0.01));
  CHECK(set.metaDataEncodingNoClassMoves);
}

TEST_CASE("Metadata encoding: rejects unsupported configurations [fast][core][meta-data-encoding]")
{
  auto throws = [](const std::string& flags) {
    CHECK_THROWS_AS(encodingConfig(flags), std::runtime_error);
  };
  throws("--directed");
  throws("--flow-model directed");
  throws("--flow-model undirdir");
  throws("--regularized");
  throws("--recorded-teleportation");
  throws("--variable-markov-time");
  throws("--markov-time 2");
  throws("--columnar");
  throws("--non-redundant");
  throws("--bipartite-map-equation");
  throws("--meta-data-encoding-prob 0");
  throws("--meta-data-encoding-prob 1.5");
  throws("--meta-data-encoding-ratio 0.5");
}

TEST_CASE("Metadata encoding: rejects input it cannot code [fast][core][meta-data-encoding]")
{
  SUBCASE("no metadata")
  {
    InfomapWrapper im(defaultFlags("--meta-data-encoding"));
    im.addLink(0, 1);
    im.addLink(1, 2);
    CHECK_THROWS_AS(im.run(), std::runtime_error);
  }
  SUBCASE("state input")
  {
    InfomapWrapper im(defaultFlags("--meta-data-encoding"));
    im.readInputData(networkFixturePath("states.net"));
    CHECK_THROWS_AS(im.run(), std::runtime_error);
  }
}

TEST_CASE("Metadata encoding: the coded flow keeps every walker [fast][core][meta-data-encoding]")
{
  for (const char* flags : { longWalks, shortWalks }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags(flags));
    addRingOfCliques(im, 6, 9, 3);
    im.run();

    const auto flow = im.search().tree().metaDataEncodingFlow();
    REQUIRE(flow);
    CHECK(flow->numNodes == 54);
    CHECK(flow->numClasses == 3);
    // The network's own modules are the cliques, and a cell is one class in one clique
    CHECK(flow->numCells == 18);
    CHECK(flow->maxRowSumError < 1e-9);

    double sumCoded = 0.0;
    double sumVisits = 0.0;
    for (unsigned int node = 0; node < flow->numNodes; ++node) {
      sumCoded += flow->codedFlow[node];
      sumVisits += flow->visitRate[node];
      // Every coded step into a node is followed by one out of it
      CHECK(flow->enterFlow[node] == doctest::Approx(flow->codedFlow[node]).epsilon(1e-10));
      CHECK(flow->exitFlow[node] == doctest::Approx(flow->visitRate[node]).epsilon(1e-10));
    }
    CHECK(sumCoded == doctest::Approx(1.0).epsilon(1e-10));
    CHECK(sumVisits == doctest::Approx(1.0).epsilon(1e-10));
  }
}

TEST_CASE("Metadata encoding: codelengths of given partitions match the closed form [fast][core][meta-data-encoding]")
{
  // Reference values from the exact resolvent of the walk, R = P (I - D P)^-1 E per class:
  // the map equation on the dense network of every coded transition, from an independent
  // implementation. The objective keeps the flows that differ by the tolerance from an even
  // spread, so it reaches these values as the tolerance goes to zero.
  const char* const allFlows = " --meta-data-encoding-tolerance 1e-10";
  SUBCASE("long walks that seldom stop in another class")
  {
    for (const char* tolerance : { allFlows, "" }) {
      CAPTURE(tolerance);
      const double margin = tolerance == allFlows ? 1e-7 : 3e-3;
      InfomapWrapper im(defaultFlags(std::string(longWalks) + tolerance));
      addRingOfCliques(im, 6, 9, 3);
      im.run();
      const auto flow = im.search().tree().metaDataEncodingFlow();
      REQUIRE(flow);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, oneModule(54)) - 5.752873769231) < margin);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, cliqueModules(54, 9)) - 5.603949216605) < margin);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, classModules(54, 9, 3)) - 4.374947124440) < margin);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, flow->nodeCell) - 4.817378775071) < margin);
    }
  }
  SUBCASE("every step coded in the own class")
  {
    for (const char* tolerance : { allFlows, "" }) {
      CAPTURE(tolerance);
      const double margin = tolerance == allFlows ? 1e-7 : 1e-4;
      InfomapWrapper im(defaultFlags(std::string(shortWalks) + tolerance));
      addRingOfCliques(im, 8, 6, 3);
      im.run();
      const auto flow = im.search().tree().metaDataEncodingFlow();
      REQUIRE(flow);
      // Few nodes, and many of them linked: the flows come from the direct solve
      CHECK(flow->direct);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, oneModule(48)) - 5.577004671363) < margin);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, cliqueModules(48, 6)) - 3.782973098717) < margin);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, classModules(48, 6, 3)) - 5.250591403758) < margin);
      CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, flow->nodeCell) - 3.915377196179) < margin);
    }
  }
  SUBCASE("a sparse network, where the sweeps cost less than the direct solve")
  {
    for (const char* walks : { shortWalks, longWalks }) {
      for (const char* tolerance : { allFlows, "" }) {
        CAPTURE(walks);
        CAPTURE(tolerance);
        const bool isShort = walks == shortWalks;
        const double margin = tolerance == allFlows ? 1e-7 : 1e-3;
        InfomapWrapper im(defaultFlags(std::string(walks) + tolerance));
        addRingOfCliques(im, 40, 5, 3);
        im.run();
        const auto flow = im.search().tree().metaDataEncodingFlow();
        REQUIRE(flow);
        CHECK(flow->exact);
        CHECK_FALSE(flow->direct);
        CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, oneModule(200)) - (isShort ? 7.576081184880 : 7.634825614410)) < margin);
        CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, cliqueModules(200, 5)) - (isShort ? 4.506046220348 : 8.026014225646)) < margin);
        CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, classModules(200, 5, 3)) - (isShort ? 7.467338496740 : 6.351953280536)) < margin);
        CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*flow, cliqueClassModules(200, 5, 3)) - (isShort ? 5.457339032679 : 7.773485588661)) < margin);
      }
    }
  }
}

TEST_CASE("Metadata encoding: above the size limit the flows into the cells come from sweeps and stay close to the exact ones [fast][core][meta-data-encoding]")
{
  const char* const sweeps = " --meta-data-encoding-exact-limit 0";
  SUBCASE("the limit picks the way the flows into the cells are solved")
  {
    for (const char* limit : { "", " --meta-data-encoding-exact-limit 54", " --meta-data-encoding-exact-limit 53" }) {
      CAPTURE(limit);
      InfomapWrapper im(defaultFlags(std::string(shortWalks) + limit));
      addRingOfCliques(im, 6, 9, 3);
      im.run();
      const auto flow = im.search().tree().metaDataEncodingFlow();
      REQUIRE(flow);
      const bool withinLimit = std::string(limit).find("53") == std::string::npos;
      CHECK(flow->exact == withinLimit);
      // The direct solve is one way to the exact flows, so it follows the limit
      CHECK(flow->direct == withinLimit);
    }
  }
  SUBCASE("the coded flow keeps every walker")
  {
    for (const char* flags : { longWalks, shortWalks }) {
      CAPTURE(flags);
      InfomapWrapper im(defaultFlags(std::string(flags) + sweeps));
      addRingOfCliques(im, 6, 9, 3);
      im.run();
      const auto flow = im.search().tree().metaDataEncodingFlow();
      REQUIRE(flow);
      CHECK(flow->numCells == 18);
      CHECK(flow->maxRowSumError < 1e-9);
      double sumCoded = 0.0;
      for (unsigned int node = 0; node < flow->numNodes; ++node) {
        sumCoded += flow->codedFlow[node];
        CHECK(flow->enterFlow[node] == doctest::Approx(flow->codedFlow[node]).epsilon(1e-10));
        CHECK(flow->exitFlow[node] == doctest::Approx(flow->visitRate[node]).epsilon(1e-10));
      }
      CHECK(sumCoded == doctest::Approx(1.0).epsilon(1e-10));
      checkApproxCodelength(im.codelength(), MetaDataEncodingMapEquation::codelength(*flow, foundModules(im)), 1e-9);
    }
  }
  SUBCASE("codelengths of given partitions")
  {
    // The same references as for the exact flows, in bits. The sweeps drop flows below the
    // tolerance, which costs the most where the walks are long.
    InfomapWrapper longRun(defaultFlags(std::string(longWalks) + sweeps));
    addRingOfCliques(longRun, 6, 9, 3);
    longRun.run();
    const auto longFlow = longRun.search().tree().metaDataEncodingFlow();
    REQUIRE(longFlow);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*longFlow, oneModule(54)) - 5.752873769231) < 0.02);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*longFlow, cliqueModules(54, 9)) - 5.603949216605) < 0.02);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*longFlow, classModules(54, 9, 3)) - 4.374947124440) < 0.02);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*longFlow, longFlow->nodeCell) - 4.817378775071) < 0.02);

    InfomapWrapper shortRun(defaultFlags(std::string(shortWalks) + sweeps));
    addRingOfCliques(shortRun, 8, 6, 3);
    shortRun.run();
    const auto shortFlow = shortRun.search().tree().metaDataEncodingFlow();
    REQUIRE(shortFlow);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*shortFlow, oneModule(48)) - 5.577004671363) < 0.001);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*shortFlow, cliqueModules(48, 6)) - 3.782973098717) < 0.001);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*shortFlow, classModules(48, 6, 3)) - 5.250591403758) < 0.001);
    CHECK(std::abs(MetaDataEncodingMapEquation::codelength(*shortFlow, shortFlow->nodeCell) - 3.915377196179) < 0.001);
  }
}

TEST_CASE("Metadata encoding: the search tracks the codelength of the partition it returns [fast][core][meta-data-encoding]")
{
  for (const char* flags : { longWalks, shortWalks }) {
    for (const char* searchFlags : { "", " --meta-data-encoding-no-class-moves", " --num-trials 3", " --num-trials 3 --parallel-trials" }) {
      CAPTURE(flags);
      CAPTURE(searchFlags);
      InfomapWrapper im(defaultFlags(std::string(flags) + searchFlags));
      addRingOfCliques(im, 6, 9, 3);
      im.run();
      const auto flow = im.search().tree().metaDataEncodingFlow();
      REQUIRE(flow);
      checkApproxCodelength(im.codelength(), MetaDataEncodingMapEquation::codelength(*flow, foundModules(im)), 1e-9);
      // Never worse than all nodes in one module
      CHECK(im.codelength() <= MetaDataEncodingMapEquation::codelength(*flow, oneModule(54)) + 1e-9);
    }
  }
}

TEST_CASE("Metadata encoding: class moves gather a class that node and module moves leave spread out [fast][core][meta-data-encoding]")
{
  // With long walks the classes are the best of the simple partitions, far from the cliques
  // that the links suggest. No pair of modules gains from merging on the way there.
  InfomapWrapper withMoves(defaultFlags(longWalks));
  addRingOfCliques(withMoves, 6, 9, 3);
  withMoves.run();
  const auto flow = withMoves.search().tree().metaDataEncodingFlow();
  REQUIRE(flow);
  CHECK(withMoves.codelength() <= MetaDataEncodingMapEquation::codelength(*flow, classModules(54, 9, 3)) + 1e-9);

  InfomapWrapper withoutMoves(defaultFlags(std::string(longWalks) + " --meta-data-encoding-no-class-moves"));
  addRingOfCliques(withoutMoves, 6, 9, 3);
  withoutMoves.run();
  CHECK(withMoves.codelength() <= withoutMoves.codelength() + 1e-9);
}

TEST_CASE("Metadata encoding: the search finds the cliques when every step is coded in the own class [fast][core][meta-data-encoding]")
{
  InfomapWrapper im(defaultFlags(shortWalks));
  addRingOfCliques(im, 8, 6, 3);
  im.run();
  const auto flow = im.search().tree().metaDataEncodingFlow();
  REQUIRE(flow);
  CHECK(im.codelength() <= MetaDataEncodingMapEquation::codelength(*flow, cliqueModules(48, 6)) + 1e-9);
}

TEST_CASE("Metadata encoding: a search from a given partition does not end above it [fast][core][meta-data-encoding]")
{
  InfomapWrapper reference(defaultFlags(longWalks));
  addRingOfCliques(reference, 6, 9, 3);
  reference.run();
  const auto flow = reference.search().tree().metaDataEncodingFlow();
  REQUIRE(flow);
  const double cliqueCodelength = MetaDataEncodingMapEquation::codelength(*flow, cliqueModules(54, 9));

  InfomapWrapper im(defaultFlags(longWalks));
  addRingOfCliques(im, 6, 9, 3);
  std::map<unsigned int, unsigned int> start;
  for (unsigned int node = 0; node < 54; ++node)
    start[node] = node / 9;
  setInitialPartition(im, start);
  im.run();
  CHECK(im.codelength() <= cliqueCodelength + 1e-9);
  REQUIRE(im.search().tree().metaDataEncodingFlow());
  checkApproxCodelength(im.codelength(), MetaDataEncodingMapEquation::codelength(*im.search().tree().metaDataEncodingFlow(), foundModules(im)), 1e-9);
}

TEST_CASE("Metadata encoding: with one class the coded flow is the flow of the plain walk [fast][core][meta-data-encoding]")
{
  // Every step is coded at once, so the coded links are the links of the network and nothing
  // is coded late. Self-steps aside, the result is the two-level map equation.
  InfomapWrapper im(defaultFlags("--meta-data-encoding"));
  addRingOfCliques(im, 6, 9, 1);
  im.run();
  const auto flow = im.search().tree().metaDataEncodingFlow();
  REQUIRE(flow);
  CHECK(flow->numClasses == 1);
  for (unsigned int node = 0; node < flow->numNodes; ++node)
    CHECK(flow->codedFlow[node] == doctest::Approx(flow->visitRate[node]).epsilon(1e-10));

  InfomapWrapper plain(defaultFlags("--two-level"));
  addRingOfCliques(plain, 6, 9, 1);
  plain.run();
  checkApproxCodelength(im.codelength(), plain.codelength(), 1e-9);
}

TEST_CASE("Metadata encoding: weighted links and nodes without a class are coded [fast][core][meta-data-encoding]")
{
  InfomapWrapper im(defaultFlags(longWalks));
  for (unsigned int clique = 0; clique < 4; ++clique) {
    const unsigned int first = clique * 5;
    for (unsigned int i = 0; i < 5; ++i) {
      for (unsigned int j = i + 1; j < 5; ++j)
        im.addLink(first + i, first + j, 1.0 + 0.5 * ((i + j) % 3));
    }
    im.addLink(first + 4, ((clique + 1) % 4) * 5, 0.5);
  }
  // Every third node has no class
  for (unsigned int node = 0; node < 20; ++node) {
    if (node % 3 != 0)
      im.addMetaData(node, static_cast<int>(node % 2));
  }
  im.run();
  const auto flow = im.search().tree().metaDataEncodingFlow();
  REQUIRE(flow);
  CHECK(flow->numClasses == 3);
  CHECK(flow->maxRowSumError < 1e-9);
  double sumCoded = 0.0;
  for (unsigned int node = 0; node < flow->numNodes; ++node)
    sumCoded += flow->codedFlow[node];
  CHECK(sumCoded == doctest::Approx(1.0).epsilon(1e-10));
  checkApproxCodelength(im.codelength(), MetaDataEncodingMapEquation::codelength(*flow, foundModules(im)), 1e-9);
}

} // namespace test
} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
