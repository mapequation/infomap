#include "vendor/doctest.h"

#include "Infomap.h"
#include "core/ReleasedLeafNodes.h"
#include "TestUtils.h"
#include "core/ColumnarBoundaryFlow.h"
#include "core/ColumnarLeafLevel.h"
#include "core/ColumnarStack.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using InfomapWrapper = infomap::test::InfomapWithTestEngine;

std::vector<double> trialCodelengths(const std::string& extraFlags)
{
  InfomapWrapper im("--silent --columnar --seed 7 --num-trials 4 --no-file-output " + extraFlags);
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();
  infomap::test::checkRunSanity(im);
  return im.codelengths();
}

void checkSameTrials(const std::vector<double>& parallel, const std::vector<double>& serial)
{
  REQUIRE(parallel.size() == 4);
  REQUIRE(serial.size() == 4);
  for (unsigned int i = 0; i < parallel.size(); ++i)
    CHECK(parallel[i] == doctest::Approx(serial[i]));
}

} // namespace

// The best tree is repaired and its unprofitable modules dissolved after the last trial, which
// only lowers its codelength. Without --columnar the two are equal (test_infomap_wrapper.cpp).
TEST_CASE("Columnar: the reported codelength is at most that of the best trial [fast][core][lifecycle][columnar][openmp]")
{
  for (const std::string flags : { "", " --parallel-trials" }) {
    unsigned int numRunsWithLaterBest = 0;
    for (unsigned int seed = 1; seed <= 5; ++seed) {
      CAPTURE(flags);
      CAPTURE(seed);
      InfomapWrapper im("--silent --columnar --no-file-output --num-trials 5 --seed " + std::to_string(seed) + flags);
      im.readInputData(infomap::test::repoPath("examples/notebooks/data/jazz.net"));
      im.run();

      infomap::test::checkRunSanity(im);
      const auto& codelengths = im.codelengths();
      REQUIRE(codelengths.size() == 5);
      const double best = *std::min_element(codelengths.begin(), codelengths.end());
      CHECK(im.codelength() <= best + 1e-9);
      if (best < codelengths.front() - 1e-9)
        ++numRunsWithLaterBest;
    }
    CHECK(numRunsWithLaterBest > 0);
  }
}

TEST_CASE("Columnar: converge stops trials on a codelength plateau within the cap [fast][core][lifecycle][columnar]")
{
  const unsigned int cap = 30;
  InfomapWrapper im("--silent --columnar --seed 1 --converge --num-trials " + std::to_string(cap));
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();

  infomap::test::checkRunSanity(im);
  const auto& codelengths = im.codelengths();
  const unsigned int minTrials = infomap::Config::convergeMinTrials;
  CHECK(codelengths.size() >= minTrials);
  CHECK(codelengths.size() <= cap);
  REQUIRE_FALSE(codelengths.empty());
  CHECK(im.codelength() <= *std::min_element(codelengths.begin(), codelengths.end()) + 1e-9);
}

// Compared with one serial run of four trials, and not with four runs of one trial: the trials
// alternate between two ways to build the hierarchy, by their index, and a run of one trial is
// always the first of them.
TEST_CASE("Columnar: parallel trials match serial trials [fast][core][lifecycle][columnar][openmp]")
{
  for (const std::string flags : { "", "--variable-markov-time", "--entropy-corrected", "--markov-time 1.5" }) {
    CAPTURE(flags);
    checkSameTrials(trialCodelengths(flags + " --parallel-trials"), trialCodelengths(flags));
  }
}

// Hard cluster data needs the leaf nodes of the tree, and not the leaf level that the workers
// share.
TEST_CASE("Columnar: parallel trials with hard cluster-data match serial trials [fast][core][lifecycle][columnar][openmp]")
{
  const auto run = [](const std::string& flags) {
    InfomapWrapper im("--silent --columnar --seed 7 --num-trials 4 --no-file-output --cluster-data "
                      + infomap::test::clusterFixturePath("twotriangles_two_modules.clu") + flags);
    im.getConfig().clusterDataIsHard = true;
    im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
    im.run();
    infomap::test::checkRunSanity(im);
    CHECK(im.numLeafNodes() == 6);
    CHECK(im.numTopModules() == 2);
    infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
    return im.codelengths();
  };
  checkSameTrials(run(" --parallel-trials"), run(""));
}

// The two-level search that a run makes when its trials end in one module was left out if the
// partition came from a file. Which seeds end there differs between standard libraries.
TEST_CASE("Columnar: a start partition from a file or from the caller gives the same result [fast][core][lifecycle][columnar]")
{
  const std::map<unsigned int, unsigned int> partition { { 0, 2 }, { 1, 1 }, { 2, 2 }, { 3, 2 }, { 4, 1 }, { 5, 1 }, { 6, 1 }, { 7, 2 }, { 8, 2 } };
  const std::string file = "columnar_start_partition.clu";
  {
    std::ofstream out(file);
    for (const auto& node : partition)
      out << node.first << ' ' << node.second << '\n';
  }
  const auto run = [&partition](const std::string& flags, bool isGivenByCaller) {
    InfomapWrapper im("--silent --no-file-output --columnar --directed " + flags);
    im.addNode(4);
    for (const auto& link : std::vector<std::tuple<unsigned int, unsigned int, double>> { std::make_tuple(1, 8, 1.0), std::make_tuple(3, 6, 1.0), std::make_tuple(0, 6, 1.0), std::make_tuple(5, 2, 1.0), std::make_tuple(5, 7, 0.5), std::make_tuple(1, 5, 0.5), std::make_tuple(7, 0, 1.0), std::make_tuple(8, 1, 0.5), std::make_tuple(6, 8, 1.0) })
      im.addLink(std::get<0>(link), std::get<1>(link), std::get<2>(link));
    if (isGivenByCaller)
      infomap::test::setInitialPartition(im, partition);
    im.run();
    return im.codelength();
  };
  for (unsigned int seed = 1; seed <= 100; ++seed) {
    CAPTURE(seed);
    const std::string flags = "--seed " + std::to_string(seed);
    CHECK(run(flags + " --cluster-data " + file, false) == doctest::Approx(run(flags, true)));
  }
  std::remove(file.c_str());
}

// The given tree is kept, as the search finds nothing better, and is worse than one module. Its
// leaf nodes lie at different depths, and only the first one was lifted all the way, so the modules
// around the others stayed. The next trial never ended.
TEST_CASE("Columnar: a given tree of mixed depth that is worse than one module is replaced by one module [fast][core][lifecycle][columnar]")
{
  const std::string file = "columnar_mixed_depth.tree";
  {
    std::ofstream out(file);
    out << "1:1 0.1 \"3\" 3\n2:1:1 0.1 \"2\" 2\n2:2:1:1:1 0.1 \"0\" 0\n2:2:1:1:2 0.1 \"1\" 1\n";
  }
  InfomapWrapper im("--silent --no-file-output --columnar --non-redundant --num-trials 3 --flow-model rawdir --cluster-data " + file);
  im.addNode(0);
  im.addLink(2, 1, 3.0);
  im.addLink(3, 2, 1.0);
  im.run();
  CHECK(im.numTopModules() == 1);
  CHECK(im.maxTreeDepth() == 2);
  CHECK(im.root().firstChild()->childDegree() == 4);
  std::remove(file.c_str());
}

// The modules are interleaved, so that no leaf node is in the module of the one before it.
TEST_CASE("Columnar: a tree made from the levels of a search is the one made from paths [fast][core][lifecycle][columnar][tree]")
{
  using infomap::IdVector;
  struct OpenInfomap : infomap::test::InfomapWithTestEngine {
    using InfomapWithTestEngine::InfomapWithTestEngine;
    using InfomapWrapper::m_search;
  };
  using Node = std::tuple<std::vector<unsigned int>, unsigned int, double, double, double, double>;

  for (const std::string flags : { "", " --two-level" }) {
    for (const bool isDeep : { false, true }) {
      CAPTURE(flags);
      CAPTURE(isDeep);
      const auto nodesOf = [&](bool fromPaths) {
        OpenInfomap im("--silent --no-file-output --no-infomap" + flags);
        im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
        im.run();
        im.m_search.reset();
        const auto& leafNodes = im.leafNodes();
        REQUIRE(leafNodes.size() == 27);

        IdVector<int> moduleOfLeaf(leafNodes.size());
        infomap::NodePaths paths;
        for (unsigned int i = 0; i < leafNodes.size(); ++i) {
          moduleOfLeaf[i] = i % 9;
          paths.emplace_back(leafNodes[i]->stateId, isDeep ? infomap::Path { i % 9 % 3 + 1, i % 9 + 1, 1 } : infomap::Path { i % 9 + 1, 1 });
        }
        const infomap::ColumnarLevel leaves = infomap::makeColumnarLeafLevel(leafNodes);
        const auto flow = infomap::ColumnarBoundaryFlow::forLeaves(leaves, true, false);
        infomap::ColumnarStack stack;
        stack.bind(leaves, flow);
        stack.setFlat(moduleOfLeaf, 9);
        if (isDeep)
          stack.pushLevel({ 0, 1, 2, 0, 1, 2, 0, 1, 2 }, 3);

        if (fromPaths)
          im.m_search.initTree(paths);
        else
          im.m_search.initTree(stack);
        std::vector<Node> nodes { Node({}, 0, im.getHierarchicalCodelength(), im.getIndexCodelength(), 0.0, 0.0) };
        for (auto it(im.iterTree()); !it.isEnd(); ++it)
          nodes.emplace_back(it.path(), it->stateId, it->data.flow, it->data.enterFlow, it->data.exitFlow, it->codelength);
        return nodes;
      };
      const auto expected = nodesOf(true);
      CHECK(expected.size() == 2 + 27 + (!isDeep ? 9 : flags.empty() ? 12 : 3));
      CHECK(nodesOf(false) == expected);
    }
  }
}

TEST_CASE("Columnar: a second run on the same instance gives the same result [fast][core][lifecycle][columnar]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--columnar"));
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();
  infomap::test::checkRunSanity(im);
  const auto partition = infomap::test::canonicalPartition(im.getModules());
  const auto codelength = im.codelength();
  const auto indexCodelength = im.getIndexCodelength();

  im.run();
  infomap::test::checkRunSanity(im);
  CHECK(infomap::test::canonicalPartition(im.getModules()) == partition);
  CHECK(im.codelength() == doctest::Approx(codelength));
  CHECK(im.getIndexCodelength() == doctest::Approx(indexCodelength));
}

// The search releases the leaf nodes while it works on the stack. An objective has data in the nodes
// of a network with state nodes, and some flow models have teleportation there.
TEST_CASE("Columnar: released leaf nodes come back as they were [fast][core][lifecycle][columnar]")
{
  using infomap::InfoNode;
  using infomap::ReleasedLeafNodes;
  struct OpenInfomap : infomap::test::InfomapWithTestEngine {
    using InfomapWithTestEngine::InfomapWithTestEngine;
    using InfomapWrapper::m_search;
  };
  using Fields = std::tuple<unsigned int, unsigned int, unsigned int, bool, double, double, double, double, double, std::size_t>;
  using Edges = std::vector<std::pair<unsigned int, double>>;
  const auto contentOf = [](InfomapWrapper& im) {
    std::vector<std::pair<Fields, Edges>> content;
    infomap::PartitionTree::EdgeScratch scratch;
    for (InfoNode* leaf : im.leafNodes()) {
      const auto& data = leaf->data;
      Edges edges;
      for (const auto& edge : im.search().tree().outEdges(*leaf, scratch))
        edges.emplace_back(edge.neighbour->stateId, edge.flow);
      content.emplace_back(Fields(leaf->stateId, leaf->physicalId, leaf->layerId, leaf->dangling, data.flow, data.enterFlow, data.exitFlow, data.teleportFlow, data.teleportWeight, leaf->objectiveData.physicalNodes.size()), std::move(edges));
      CHECK(leaf->parent() == &im.root());
    }
    return content;
  };

  for (const std::string network : { "examples/networks/ninetriangles.net", "examples/networks/states.net", "examples/networks/multilayer.net" }) {
    for (const std::string flags : { "", " --directed", " --directed --recorded-teleportation" }) {
      CAPTURE(network);
      CAPTURE(flags);
      OpenInfomap im("--silent --no-file-output --columnar --no-infomap" + flags);
      im.readInputData(infomap::test::repoPath(network));
      im.run();
      auto& tree = im.m_search.tree().moduleTree();
      tree.removeModules();
      const auto before = contentOf(im);
      REQUIRE_FALSE(before.empty());
      REQUIRE(ReleasedLeafNodes::supports(tree));
      {
        const ReleasedLeafNodes released(tree);
        CHECK(tree.numLeafNodes() == 0);
        CHECK(im.root().childDegree() == 0);
      }
      CHECK(im.root().childDegree() == before.size());
      CHECK(contentOf(im) == before);
    }
  }
}

TEST_CASE("Columnar: the leaf nodes have the same edges as in the tree engine, without storing them [fast][core][lifecycle][columnar][tree]")
{
  using infomap::InfoNode;
  struct Edge {
    unsigned int node, neighbour;
    double flow;
    bool operator==(const Edge& other) const { return node == other.node && neighbour == other.neighbour && flow == other.flow; }
  };
  const auto edgesOf = [](InfomapWrapper& im, bool out) {
    std::vector<Edge> edges;
    infomap::PartitionTree::EdgeScratch scratch;
    for (InfoNode* leaf : im.leafNodes()) {
      const std::size_t before = edges.size();
      for (const auto& edge : out ? im.search().tree().outEdges(*leaf, scratch) : im.search().tree().inEdges(*leaf, scratch))
        edges.push_back({ leaf->stateId, edge.neighbour->stateId, edge.flow });
      CHECK((out ? im.search().tree().outDegree(*leaf) : im.search().tree().inDegree(*leaf)) == edges.size() - before);
    }
    return edges;
  };

  for (const std::string network : { "examples/networks/ninetriangles.net", "examples/networks/states.net", "examples/networks/multilayer.net" }) {
    for (const std::string flags : { "", " --two-level", " --directed", " --markov-time 1.5" }) {
      CAPTURE(network);
      CAPTURE(flags);
      InfomapWrapper stored("--silent --no-file-output --seed 3" + flags);
      stored.readInputData(infomap::test::repoPath(network));
      stored.run();
      InfomapWrapper im("--silent --no-file-output --seed 3 --columnar" + flags);
      im.readInputData(infomap::test::repoPath(network));
      // The second run makes the leaf nodes again
      for (int run = 0; run < 2; ++run) {
        im.run();
        infomap::test::checkRunSanity(im);
        for (const InfoNode* leaf : im.leafNodes()) {
          CHECK(im.search().tree().hasLeafLevelEdges(*leaf));
          CHECK(leaf->outDegree() + leaf->inDegree() == 0);
        }
        CHECK_FALSE(im.search().tree().hasLeafLevelEdges(im.search().tree().root()));
        CHECK(edgesOf(im, true) == edgesOf(stored, true));
#if INFOMAP_CHECK_INVARIANTS
        const bool haveIncomingEdges = true;
#else
        const bool haveIncomingEdges = im.getConfig().columnarClassic;
#endif
        if (haveIncomingEdges)
          CHECK(edgesOf(im, false) == edgesOf(stored, false));
        else // Nobody needs the incoming edges, so the search does not make them
          CHECK_THROWS_AS(edgesOf(im, false), std::logic_error);
      }
    }
  }
}

// On the command line the network releases its links as soon as the leaf level has them, before the
// leaf nodes are made. What the run says about the links has to be the same as in a library.
TEST_CASE("Columnar: a run on the command line gives the same result as in a library [fast][core][lifecycle][columnar]")
{
  for (const std::string network : { "examples/networks/ninetriangles.net", "examples/networks/states.net", "examples/networks/multilayer.net" }) {
    for (const std::string flags : { "", " --directed", " --directed --recorded-teleportation", " --markov-time 1.5", " --entropy-corrected", " --num-trials 3" }) {
      CAPTURE(network);
      CAPTURE(flags);
      const auto runWith = [&](bool isCLI) {
        const std::string networkFile = isCLI ? infomap::test::repoPath(network) + " " : "";
        auto im = std::make_unique<InfomapWrapper>(infomap::Config(networkFile + "--silent --no-file-output --seed 3 --columnar" + flags, isCLI));
        if (!isCLI)
          im->readInputData(infomap::test::repoPath(network));
        im->run();
        infomap::test::checkRunSanity(*im);
        return im;
      };
      const auto library = runWith(false);
      const auto commandLine = runWith(true);
      CHECK(library->network().haveStoredLinks());
      CHECK_FALSE(commandLine->network().haveStoredLinks());

      CHECK(commandLine->codelength() == library->codelength());
      CHECK(commandLine->getEntropyRate() == library->getEntropyRate());
      CHECK(commandLine->network().numLinks() == library->network().numLinks());
      CHECK(infomap::test::canonicalPartition(commandLine->getModules(1, true)) == infomap::test::canonicalPartition(library->getModules(1, true)));
      REQUIRE(commandLine->leafNodes().size() == library->leafNodes().size());
      for (std::size_t i = 0; i < library->leafNodes().size(); ++i)
        CHECK(commandLine->leafNodes()[i]->dangling == library->leafNodes()[i]->dangling);
    }
  }
}
