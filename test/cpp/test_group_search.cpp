#include "TestUtils.h"
#include "core/ColumnarLeafLevel.h"
#include "core/ColumnarLevel.h"
#include "search/columnar/FlowGraph.h"
#include "search/columnar/GroupHierarchy.h"
#include "search/columnar/GroupMover.h"
#include "search/columnar/GroupSearch.h"
#include "search/columnar/GroupTuning.h"
#include "search/columnar/ModuleRenewal.h"

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// The search that --columnar uses for the standard map equation, and its parts. What a part says that the
// codelength gets is compared with the codelength of the modules that it gives, and that of a whole search
// with what the objective of the tree engine gives for the tree.

namespace infomap {
namespace test {

namespace {

  enum class Kind { undirected,
                    directed,
                    states };

  const std::vector<Kind> allKinds { Kind::undirected, Kind::directed, Kind::states };

  // Groups of 8 nodes in groups of 4 groups, with fewer links between the groups than in them
  ColumnarLevel randomLeaves(int numNodes, Kind kind, unsigned int seed)
  {
    std::mt19937 random(seed);
    const auto below = [&](int n) { return static_cast<int>(random() % static_cast<unsigned int>(n)); };
    std::vector<std::map<int, double>> links(static_cast<std::size_t>(numNodes));
    double sum = 0.0;
    for (int i = 0; i < 4 * numNodes; ++i) {
      const int source = below(numNodes);
      const int size = below(4) != 0 ? 8 : below(3) != 0 ? 32
                                                         : numNodes;
      const int target = std::min(source / size * size + below(size), numNodes - 1);
      if (source == target)
        continue;
      const double weight = 1 + below(3);
      links[static_cast<std::size_t>(source)][target] += weight;
      sum += weight;
    }
    ColumnarLevel leaves;
    leaves.n = numNodes;
    for (auto* column : { &leaves.flow, &leaves.enter, &leaves.exit })
      column->assign(numNodes, 0.0);
    leaves.outStart.push_back(0);
    for (int source = 0; source < numNodes; ++source) {
      for (const auto& link : links[static_cast<std::size_t>(source)]) {
        const double flow = link.second / sum;
        leaves.outTarget.push_back(link.first);
        leaves.outFlow.push_back(flow);
        leaves.flow[source] += flow / 2;
        leaves.flow[link.first] += flow / 2;
        const bool isUndirected = kind != Kind::directed;
        leaves.exit[source] += isUndirected ? flow / 2 : flow;
        leaves.enter[link.first] += isUndirected ? flow / 2 : flow;
        if (isUndirected) {
          leaves.enter[source] += flow / 2;
          leaves.exit[link.first] += flow / 2;
        }
      }
      leaves.outStart.push_back(static_cast<int>(leaves.outTarget.size()));
    }
    return leaves;
  }

  FlowGraph randomGraph(int numNodes, Kind kind, unsigned int seed)
  {
    IdVector<int> physicalNodes;
    if (kind == Kind::states) {
      for (int node = 0; node < numNodes; ++node)
        physicalNodes.push_back(node % (numNodes / 3));
    }
    return makeFlowGraph(randomLeaves(numNodes, kind, seed), kind != Kind::directed, physicalNodes);
  }

  UnitModules randomModules(int numUnits, int numModules, std::mt19937& random)
  {
    UnitModules modules;
    for (int unit = 0; unit < numUnits; ++unit) // Each module has a unit
      modules.moduleOf.push_back(unit < numModules ? unit : static_cast<int>(random() % static_cast<unsigned int>(numModules)));
    modules.numModules = numModules;
    return modules;
  }

  GroupHierarchy randomHierarchy(FlowGraph nodes, const std::vector<int>& numModules, unsigned int seed)
  {
    std::mt19937 random(seed);
    GroupHierarchy hierarchy(std::move(nodes));
    for (const int n : numModules)
      hierarchy.setModules(hierarchy.topLevel(), randomModules(hierarchy.level(hierarchy.topLevel()).n, n, random));
    return hierarchy;
  }

  // The codelength from the flow of the nodes and the links alone
  double codelengthFromScratch(const GroupHierarchy& hierarchy)
  {
    using infomath::plogp;
    const FlowGraph& nodes = hierarchy.level(0);
    IdVector<int> moduleOfNode = hierarchy.moduleOf(0);
    IdVector<double> useBelow; // Of the codebook of each module, by the modules in it
    IdVector<int> numBelow;
    double sum = 0.0;
    double indexUse = 0.0;
    for (int k = 1; k <= hierarchy.topLevel(); ++k) {
      const int n = hierarchy.level(k).n;
      IdVector<double> flow(n, 0.0), enter(n, 0.0), exit(n, 0.0);
      std::vector<std::map<int, double>> physicalFlow(static_cast<std::size_t>(n));
      for (int node = 0; node < nodes.n; ++node) {
        const int module = moduleOfNode[node];
        flow[module] += nodes.flow[node];
        physicalFlow[static_cast<std::size_t>(module)][nodes.havePhysicalNodes() ? nodes.physicalNode[node] : node] += nodes.flow[node];
        double inside = 0.0;
        nodes.forEachLink(node, [&](int neighbour, double linkFlow) { inside += moduleOfNode[neighbour] == module ? linkFlow / 2 : 0.0; });
        enter[module] += nodes.enterOf(node) - inside;
        exit[module] += nodes.exit[node] - inside;
      }
      indexUse = 0.0;
      for (int module = 0; module < n; ++module) {
        indexUse += enter[module];
        if (k == 1) {
          for (const auto& physical : physicalFlow[static_cast<std::size_t>(module)])
            sum -= plogp(physical.second);
          sum += plogp(flow[module] + exit[module]) - plogp(exit[module]) - plogp(enter[module]);
        } else if (numBelow[module] > 1) {
          sum += plogp(useBelow[module] + exit[module]) - plogp(exit[module]) - plogp(enter[module]);
        }
      }
      if (k == hierarchy.topLevel())
        break;
      const auto& above = hierarchy.moduleOf(k);
      useBelow.assign(hierarchy.level(k + 1).n, 0.0);
      numBelow.assign(hierarchy.level(k + 1).n, 0);
      for (int module = 0; module < n; ++module) {
        useBelow[above[module]] += enter[module];
        ++numBelow[above[module]];
      }
      moduleOfNode = valuesAt(above, moduleOfNode);
    }
    return sum + plogp(indexUse);
  }

  constexpr double tolerance = 1e-6; // The flow of a link is a float

  struct OpenInfomap : InfomapWrapper {
    using InfomapWrapper::InfomapWrapper;
    using InfomapWrapper::m_search;
  };

  SearchState searchState(unsigned long seed) { return { std::mt19937_64(seed), nullptr }; }

} // namespace

TEST_CASE("Group search: the codelength of a hierarchy is that of the modules in it [fast][core][columnar]")
{
  for (const Kind kind : allKinds) {
    for (unsigned int seed = 1; seed <= 5; ++seed) {
      CAPTURE(static_cast<int>(kind));
      CAPTURE(seed);
      GroupHierarchy hierarchy = randomHierarchy(randomGraph(120, kind, seed), { 40, 12, 12, 3 }, seed);
      CHECK(hierarchy.codelength() == doctest::Approx(codelengthFromScratch(hierarchy)).epsilon(tolerance));

      std::mt19937 random(seed);
      const UnitModules few = randomModules(hierarchy.level(0).n, 20, random);
      GroupHierarchy flat(hierarchy.level(0));
      flat.setModules(0, few);
      CHECK(flat.codelength() == doctest::Approx(codelengthFromScratch(flat)).epsilon(tolerance));

      // New modules of the modules in each of those above
      IdVector<int> modules;
      for (int unit = 0; unit < hierarchy.level(1).n; ++unit)
        modules.push_back(2 * hierarchy.moduleOf(1)[unit] + unit % 2);
      const Renumbering renumbering(modules, 2 * hierarchy.level(2).n);
      hierarchy.setModules(1, { renumbering.of(modules), renumbering.size() });
      CHECK(hierarchy.codelength() == doctest::Approx(codelengthFromScratch(hierarchy)).epsilon(tolerance));
    }
  }
}

TEST_CASE("Group search: to sort a hierarchy by path keeps its modules [fast][core][columnar]")
{
  for (const Kind kind : allKinds) {
    CAPTURE(static_cast<int>(kind));
    GroupHierarchy hierarchy = randomHierarchy(randomGraph(120, kind, 3), { 40, 12, 3 }, 3);
    const GroupHierarchy before = hierarchy;
    const IdVector<int> order = hierarchy.sortByPath();
    CHECK(hierarchy.codelength() == doctest::Approx(before.codelength()).epsilon(1e-12));
    CHECK(hierarchy.codelength() == doctest::Approx(codelengthFromScratch(hierarchy)).epsilon(tolerance));
    for (int k = 0; k < 3; ++k) {
      const auto& moduleOf = hierarchy.moduleOf(k);
      CHECK(std::is_sorted(moduleOf.begin(), moduleOf.end()));
    }
    // Two nodes next to each other are in the same module exactly if they were before
    for (std::size_t i = 1; i < order.size(); ++i) {
      CHECK(hierarchy.level(0).flow[i] == before.level(0).flow[order[i]]);
      CHECK((hierarchy.moduleOf(0)[i] == hierarchy.moduleOf(0)[i - 1]) == (before.moduleOf(0)[order[i]] == before.moduleOf(0)[order[i - 1]]));
    }
  }
}

TEST_CASE("Group search: each step gives the codelength that it says, and never a longer one [fast][core][columnar]")
{
  for (const Kind kind : allKinds) {
    for (unsigned int seed = 1; seed <= 10; ++seed) {
      CAPTURE(static_cast<int>(kind));
      CAPTURE(seed);
      const FlowGraph nodes = randomGraph(160, kind, seed);
      SearchState state = searchState(seed);

      GroupHierarchy flat(nodes);
      flat.setModules(0, singleModules(nodes.n));
      UnitModules modules { flat.moduleOf(0), nodes.n };
      const double ofSingles = flat.codelength();
      const double gain = moveUnits(nodes, modules, {}, state);
      flat.setModules(0, modules);
      CHECK(gain > 0.0);
      CHECK(ofSingles - gain == doctest::Approx(flat.codelength()).epsilon(tolerance));

      GroupHierarchy hierarchy = randomHierarchy(nodes, { 40, 12, 3 }, seed);
      double before = hierarchy.codelength();
      const auto checkShorter = [&] {
        const double after = hierarchy.codelength();
        CHECK(after == doctest::Approx(codelengthFromScratch(hierarchy)).epsilon(tolerance));
        CHECK(after <= before + tolerance);
        before = after;
      };
      ModuleRenewal renewal;
      renewal.renew(hierarchy, 0, state);
      checkShorter();
      tuneUnits(hierarchy, 1e-4, state);
      checkShorter();
      renewal.renew(hierarchy, 0, state);
      checkShorter();
      hierarchy.joinModules();
      checkShorter();
      hierarchy.dissolveModules();
      checkShorter();
      hierarchy.dissolveModules(GroupHierarchy::LoneModules::dissolve);
      checkShorter();

      // From random modules, where most do not pay for themselves
      hierarchy = randomHierarchy(nodes, { 100, 60, 20, 5 }, seed);
      before = hierarchy.codelength();
      hierarchy.dissolveModules();
      CHECK(hierarchy.codelength() < before);
      checkShorter();
      hierarchy.joinModules();
      checkShorter();
    }
  }
}

TEST_CASE("Group search: the renewal only searches where something has changed [fast][core][columnar]")
{
  GroupHierarchy hierarchy = randomHierarchy(randomGraph(400, Kind::undirected, 1), { 100, 20, 4 }, 1);
  SearchState state = searchState(1);
  ModuleRenewal renewal;
  for (int round = 0; round < 20; ++round)
    renewal.renew(hierarchy, 0, state);
  const auto before = state.random;
  renewal.renew(hierarchy, 0, state);
  CHECK(state.random == before);
}

TEST_CASE("Group search: the codelength is that of the tree by the objective of the tree engine [fast][core][columnar]")
{
  struct Input {
    std::string network, flags;
  };
  for (const Input& input : {
           Input { "ninetriangles.net", "" },
           Input { "ninetriangles.net", "--directed" },
           Input { "ninetriangles.net", "--markov-time 0.5" },
           Input { "states.net", "" },
           Input { "states.net", "--directed" },
           Input { "multilayer.net", "" },
           Input { "bipartite.net", "" },
       }) {
    for (const bool twoLevel : { false, true }) {
      CAPTURE(input.network);
      CAPTURE(input.flags);
      CAPTURE(twoLevel);
      OpenInfomap im(defaultFlags("--columnar " + input.flags + (twoLevel ? " --two-level" : "")));
      im.readInputData(repoPath("examples/networks/" + input.network));
      im.run();
      checkRunSanity(im);

      IdVector<int> physicalNodes;
      std::unordered_map<unsigned int, int> numberOf;
      if (im.getConfig().haveMemory()) {
        for (const InfoNode* node : im.leafNodes())
          physicalNodes.push_back(numberOf.emplace(node->physicalId, static_cast<int>(numberOf.size())).first->second);
      }
      const ColumnarLevel leaves = makeColumnarLeafLevel(im.network(), im.getConfig(), false);
      GroupSearchOptions options;
      options.twoLevel = twoLevel;
      options.seed = 7;
      const ModuleHierarchy found = searchGroups(makeFlowGraph(leaves, im.getConfig().isUndirectedClustering(), physicalNodes), options);
      CHECK((!twoLevel || found.moduleOf.size() == 1));
      im.m_search.initTree(found.moduleOf);
      CHECK(im.search().tree().getHierarchicalCodelength() == doctest::Approx(found.codelength).epsilon(tolerance));
    }
  }
}

TEST_CASE("Group search: a network that is not small gets levels of modules [fast][core][columnar]")
{
  // More nodes than where the search has time for one more way to start
  for (const Kind kind : allKinds) {
    CAPTURE(static_cast<int>(kind));
    const FlowGraph nodes = randomGraph(6400, kind, 1);
    GroupSearchOptions options;
    const ModuleHierarchy found = searchGroups(nodes, options);
    CHECK(found.moduleOf.size() > 1);
    GroupHierarchy hierarchy(nodes);
    for (const auto& moduleOf : found.moduleOf)
      hierarchy.setModules(hierarchy.topLevel(), { moduleOf, *std::max_element(moduleOf.begin(), moduleOf.end()) + 1 });
    CHECK(found.codelength == doctest::Approx(codelengthFromScratch(hierarchy)).epsilon(tolerance));

    options.twoLevel = true;
    const ModuleHierarchy flat = searchGroups(nodes, options);
    CHECK(flat.moduleOf.size() == 1);
    CHECK(found.codelength < flat.codelength);
  }
}

TEST_CASE("Group search: a search stops when the poll throws [fast][core][columnar]")
{
  struct Stop {
  };
  int numPolls = 0;
  GroupSearchOptions options;
  options.pollInterrupt = [&] {
    if (++numPolls == 5)
      throw Stop();
  };
  CHECK_THROWS_AS(searchGroups(randomGraph(400, Kind::undirected, 1), options), Stop);
}

TEST_CASE("Columnar leaves options that the group search does not have to the classic search [fast][core][columnar]")
{
  const auto resultOf = [](const std::string& flags) {
    InfomapWrapper im("--silent --no-file-output --seed 5 --num-trials 2 " + flags);
    im.readInputData(repoPath("examples/networks/ninetriangles.net"));
    im.run();
    checkRunSanity(im);
    return std::make_pair(im.codelength(), im.getModules(-1));
  };
  for (const std::string flags : {
           "--entropy-corrected",
           "--preferred-number-of-modules 4",
           "--non-redundant",
           "--directed --recorded-teleportation",
           "--directed --regularized",
           "--inner-parallelization",
           "--prefer-modular-solution",
           "--fast-hierarchical-solution",
           "--tune-iteration-limit 1",
           "--tune-iteration-relative-threshold 0.01",
           "--no-infomap",
       }) {
    CAPTURE(flags);
    CHECK(resultOf("--columnar " + flags) == resultOf("--columnar-classic " + flags));
  }
  const std::string meta = " --meta-data " + fixturePath("meta/ninetriangles_crossing.meta");
  CHECK(resultOf("--columnar" + meta) == resultOf("--columnar-classic" + meta));
}

} // namespace test
} // namespace infomap
