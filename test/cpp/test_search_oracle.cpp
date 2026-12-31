#include "vendor/doctest.h"

#include "TestUtils.h"
#include "reference/MapEquationReference.h"
#include "reference/SearchOracle.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <random>
#include <set>
#include <string>
#include <vector>

// Whole runs, with every codelength that the search decides by compared with a reference that is
// written from the derivation of the map equation (reference/MapEquationReference.h).
//
// A search that minimizes another codelength than the one of the tree is not seen in any result:
// the codelength that a run reports is calculated from the tree it ends with. The networks here are
// made for all kinds of searches to happen and to matter: three levels, physical nodes in several
// modules, layers that overlap in part, self-links, nodes without out-links and uneven weights.
//
// The search tells of its steps only in builds with INFOMAP_CHECK_INVARIANTS (search/SearchObserver.h),
// as with `make test-native MODE=debug` and `make test-sanitizers`.

namespace infomap {
namespace test {

  namespace {

    using reference::Leaf;
    using reference::Leaves;
    using reference::MapEquation;

    // The same numbers on every platform, which the distributions of the standard library are not
    class Dice {
    public:
      explicit Dice(unsigned int seed) : m_engine(seed) {}
      double roll() { return m_engine() / 4294967296.0; }
      unsigned int below(unsigned int n) { return m_engine() % n; }
      double weight() { return 0.2 + 3 * std::pow(roll(), 3); }

    private:
      std::mt19937 m_engine;
    };

    // Groups of nodes in groups of groups
    struct NestedGroups {
      static constexpr unsigned int groupSize = 4;
      static constexpr unsigned int numGroups = 9;
      static constexpr unsigned int numNodes = groupSize * numGroups;

      static double linkProbability(unsigned int a, unsigned int b)
      {
        if (a == b)
          return 0.15;
        const unsigned int groupA = a / groupSize;
        const unsigned int groupB = b / groupSize;
        return groupA == groupB ? 0.85 : groupA / 3 == groupB / 3 ? 0.10
                                                                  : 0.012;
      }

      // Every eleventh node has no links out
      static bool hasLink(Dice& dice, unsigned int from, unsigned int to) { return dice.roll() < linkProbability(from, to) && from % 11 != 5; }
    };

  } // namespace

#if INFOMAP_CHECK_INVARIANTS

  namespace {

    using AddNetwork = std::function<void(InfomapWrapper&, Dice&)>;

    void addFirstOrder(InfomapWrapper& im, Dice& dice)
    {
      for (unsigned int i = 0; i < NestedGroups::numNodes; ++i) {
        for (unsigned int j = 0; j < NestedGroups::numNodes; ++j) {
          if (NestedGroups::hasLink(dice, i, j))
            im.addLink(i, j, dice.weight());
        }
      }
      // A component of its own, of which one node only links to itself
      im.addLink(100, 101, 0.5);
      im.addLink(101, 100, 0.2);
      im.addLink(101, 102, 0.1);
      im.addLink(102, 102, 0.4);
    }

    // A physical node has states in the same module, in two that share a group, and far apart
    void addStates(InfomapWrapper& im, Dice& dice)
    {
      for (unsigned int i = 0; i < NestedGroups::numNodes; ++i)
        im.addStateNode(i, 1 + (dice.below(3) == 0 ? i % 5 : dice.below(2) == 0 ? i / 2
                                                                                : i));
      addFirstOrder(im, dice);
    }

    void addLayers(InfomapWrapper& im, Dice& dice)
    {
      for (unsigned int layer = 1; layer <= 3; ++layer) {
        for (unsigned int i = 0; i < NestedGroups::numNodes; ++i) {
          for (unsigned int j = 0; j < NestedGroups::numNodes; ++j) {
            // The second layer has some of the groups and the third one others, in another order
            if ((layer == 2 && (i > 23 || j > 23)) || (layer == 3 && (i < 12 || j < 12)))
              continue;
            if (NestedGroups::hasLink(dice, i, j))
              im.addMultilayerIntraLink(layer, 1 + i, 1 + (layer == 3 ? (j + 4) % NestedGroups::numNodes : j), dice.weight());
          }
        }
      }
    }

    void addLayersWithInterLinks(InfomapWrapper& im, Dice& dice)
    {
      addLayers(im, dice);
      for (unsigned int i = 13; i <= 24; ++i) {
        im.addMultilayerInterLink(1, i, 2, dice.weight());
        im.addMultilayerInterLink(2, i, 1, dice.weight());
        im.addMultilayerInterLink(1, i, 3, 0.3 * dice.weight());
      }
    }

    void addMetaData(InfomapWrapper& im, Dice& dice)
    {
      // The categories follow the groups in part, and some nodes have none
      for (unsigned int i = 0; i < NestedGroups::numNodes; ++i) {
        if (i % 7 != 3)
          im.addMetaData(i, static_cast<int>(dice.below(4) == 0 ? dice.below(4) : i / 12));
      }
    }

    void addFirstOrderWithMetaData(InfomapWrapper& im, Dice& dice)
    {
      addFirstOrder(im, dice);
      addMetaData(im, dice);
    }

    void addBipartite(InfomapWrapper& im, Dice& dice)
    {
      im.setBipartiteStartId(NestedGroups::numNodes);
      for (unsigned int i = 0; i < NestedGroups::numNodes; ++i) {
        for (unsigned int j = 0; j < NestedGroups::numNodes; j += 2) {
          if (dice.roll() < 1.1 * NestedGroups::linkProbability(i, j ^ 1U))
            im.addLink(i, NestedGroups::numNodes + j / 2, dice.weight());
        }
      }
    }

    // Some nodes in modules that are neither the groups nor far from them
    void startFromPartition(InfomapWrapper& im, Dice& dice)
    {
      std::vector<unsigned int> nodes;
      std::vector<unsigned int> modules;
      for (unsigned int i = 0; i < NestedGroups::numNodes; ++i) {
        if (i % 7 != 2) {
          nodes.push_back(i);
          modules.push_back(dice.below(3) == 0 ? dice.below(8) : i / 6);
        }
      }
      im.setInitialPartition(nodes, modules);
    }

    // The search may merge these modules but not split them
    void startFromHardPartition(InfomapWrapper& im, Dice&)
    {
      std::vector<unsigned int> nodes;
      std::vector<unsigned int> modules;
      for (unsigned int i = 0; i < NestedGroups::numNodes; ++i) {
        if (i % 7 != 2) {
          nodes.push_back(i);
          modules.push_back(i / 2);
        }
      }
      im.setInitialPartition(nodes, modules);
      im.getConfig().clusterDataIsHard = true;
    }

    // Three levels, of which some nodes are in the wrong module
    void startFromTree(InfomapWrapper& im, Dice& dice)
    {
      for (unsigned int i = 0; i < NestedGroups::numNodes; ++i) {
        const unsigned int group = dice.below(6) == 0 ? dice.below(NestedGroups::numGroups) : i / NestedGroups::groupSize;
        im.network().addInitialPartitionPath(i, { 1 + group / 3, 1 + group % 3, 1 + i }, TreeLeafIdType::state);
      }
    }

    // The largest errors over a number of runs, and the kinds of searches that they had
    class Runs {
    public:
      explicit Runs(AddNetwork addNetwork) : m_addNetwork(std::move(addNetwork)) {}

      void run(const std::string& flags, unsigned int numNetworks = 3)
      {
        for (unsigned int seed = 1; seed <= numNetworks; ++seed) {
          CAPTURE(flags);
          CAPTURE(seed);
          InfomapWrapper im("--silent --num-trials 1 --num-threads 1 --seed " + std::to_string(seed) + " " + flags);
          Dice dice(seed);
          m_addNetwork(im, dice);
          reference::SearchOracle oracle(im, 7);
          REQUIRE_NOTHROW(im.run());
          // Far above the rounding of the running sums, which grow with the rates, and far below
          // what any term of the map equation is on these networks
          const double tolerance = 1e-10 * std::max({ 1.0, im.getOneLevelCodelength(), im.getConfig().markovTime });
          for (const auto& comparison : oracle.comparisons()) {
            const auto& compared = comparison.second;
            m_compared.insert(comparison.first);
            INFO(comparison.first << ": the search has " << compared.found << " bits, the reference " << compared.expected);
            CHECK(compared.largestError <= tolerance);
          }
        }
      }

      // Whether any run had such a search. Without it, a test would pass and not say anything.
      bool compared(const std::string& what) const { return m_compared.count(what) > 0; }

    private:
      AddNetwork m_addNetwork;
      std::set<std::string> m_compared;
    };

    void checkHaveSearchesOnAllLevels(const Runs& runs)
    {
      for (const char* search : { "network", "network, merged", "nodes in a module of network", "modules of network", "modules in a module of modules of network" }) {
        CAPTURE(search);
        CHECK(runs.compared(std::string("a move, ") + search));
        CHECK(runs.compared(std::string("tracked codelength, ") + search));
      }
      CHECK(runs.compared("tree after the search within a module, nodes in a module of network"));
      CHECK(runs.compared("tree after the recursive search, network"));
    }

  } // namespace

  TEST_CASE("Search oracle: first-order networks [fast][core][mapeq][oracle]")
  {
    Runs runs(addFirstOrder);
    for (const char* flags : { "",
                               "--directed",
                               "--directed --recorded-teleportation",
                               "--directed --recorded-teleportation --to-nodes",
                               "--regularized",
                               "--directed --regularized",
                               "--flow-model undirdir",
                               "--flow-model outdirdir",
                               "--flow-model rawdir",
                               "--markov-time 2",
                               "--directed --recorded-teleportation --markov-time 0.6",
                               "--variable-markov-time",
                               "--directed --regularized --variable-markov-time",
                               "--preferred-number-of-modules 4",
                               "--two-level",
                               "--directed -F",
                               "-FF",
                               "--no-self-links --prefer-modular-solution" })
      runs.run(flags);
    checkHaveSearchesOnAllLevels(runs);
    CHECK(runs.compared("tree after adding a level of super modules, network"));
  }

  TEST_CASE("Search oracle: state networks [fast][core][mapeq][oracle]")
  {
    Runs runs(addStates);
    for (const char* flags : { "",
                               "--directed",
                               "--directed --recorded-teleportation",
                               "--regularized",
                               "--directed --regularized",
                               "--flow-model rawdir",
                               "--directed --markov-time 0.6",
                               "--directed --variable-markov-time",
                               "--two-level --directed",
                               "--directed -F" })
      runs.run(flags);
    checkHaveSearchesOnAllLevels(runs);
    CHECK(runs.compared("tree after adding a level of super modules, network"));
  }

  TEST_CASE("Search oracle: runs from a given partition [fast][core][mapeq][oracle]")
  {
    const auto checkRunsFrom = [](const AddNetwork& addNetwork, const std::vector<const char*>& flagSets) {
      Runs soft([&](InfomapWrapper& im, Dice& dice) { addNetwork(im, dice); startFromPartition(im, dice); });
      Runs hard([&](InfomapWrapper& im, Dice& dice) { addNetwork(im, dice); startFromHardPartition(im, dice); });
      for (const char* flags : flagSets) {
        soft.run(flags);
        hard.run(flags);
      }
      CHECK(soft.compared("tracked codelength, network, merged"));
      for (const char* search : { "hard modules", "hard modules, merged", "nodes in a module of hard modules", "modules of hard modules" })
        CHECK_MESSAGE(hard.compared(std::string("a move, ") + search), search);
    };
    const std::vector<const char*> flagSets = { "", "--directed --recorded-teleportation", "--two-level", "--directed --regularized" };
    checkRunsFrom(addFirstOrder, flagSets);
    checkRunsFrom(addStates, flagSets);
    checkRunsFrom(addFirstOrderWithMetaData, flagSets);
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
    checkRunsFrom(addLayers, { "--directed", "--directed --regularized" });
#endif
  }

  TEST_CASE("Search oracle: runs from a given tree [fast][core][mapeq][oracle]")
  {
    const auto checkRunsFrom = [](const AddNetwork& addNetwork, const std::vector<const char*>& flagSets) {
      Runs runs([&](InfomapWrapper& im, Dice& dice) { addNetwork(im, dice); startFromTree(im, dice); });
      for (const char* flags : flagSets)
        runs.run(flags);
      CHECK_MESSAGE(runs.compared("tracked codelength of a given tree, network, merged"), std::string(flagSets.back()));
    };
    checkRunsFrom(addFirstOrder, { "", "--directed --recorded-teleportation", "--directed --regularized", "--entropy-corrected", "--preferred-number-of-modules 4" });
    checkRunsFrom(addStates, { "", "--directed --recorded-teleportation", "--directed --regularized" });
    checkRunsFrom(addFirstOrderWithMetaData, { "--meta-data-rate 0.3", "--meta-data-rate 0.3 --meta-data-unweighted" });
    checkRunsFrom(addBipartite, { "", "--bipartite-map-equation", "--bipartite-map-equation --node-type-flipping-rate 0.2", "--bipartite-map-equation --node-type-flipping-rate 0.5" });
  }

  TEST_CASE("Search oracle: the best of several trials [fast][core][mapeq][oracle]")
  {
    // The run ends by going back to the tree of a trial that was not the last
    Runs firstOrder(addFirstOrder);
    firstOrder.run("--num-trials 4");
    CHECK(firstOrder.compared("tracked codelength of a given tree, network, merged"));
    Runs bipartite(addBipartite);
    bipartite.run("--bipartite-map-equation --node-type-flipping-rate 0.5 --num-trials 4");
    CHECK(bipartite.compared("tracked codelength of a given tree, network, merged"));
  }

  TEST_CASE("Search oracle: multilayer networks [fast][core][mapeq][oracle]")
  {
    Runs runs(addLayers);
    for (const char* flags : { "",
                               "--directed",
                               "--directed --recorded-teleportation",
                               "--directed --multilayer-relax-rate 0.5 --multilayer-relax-limit 1",
                               "--multilayer-relax-by-jsd",
                               "--directed --multilayer-relax-to-self",
                               "--multilayer-layerwise-start",
                               "--two-level --markov-time 0.6" })
      runs.run(flags, 1);
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
    for (const char* flags : { "--regularized", "--directed --regularized", "--two-level --regularized" })
      runs.run(flags, 2);
#endif
    checkHaveSearchesOnAllLevels(runs);
  }

  TEST_CASE("Search oracle: multilayer networks with links between the layers [fast][core][mapeq][oracle]")
  {
    Runs runs(addLayersWithInterLinks);
    for (const char* flags : { "", "--directed", "--directed --recorded-teleportation" })
      runs.run(flags, 1);
    CHECK(runs.compared("a move, modules of network"));
  }

  TEST_CASE("Search oracle: meta data [fast][core][mapeq][oracle]")
  {
    Runs runs(addFirstOrderWithMetaData);
    for (const char* flags : { "--meta-data-rate 0.3",
                               "--meta-data-rate 1.5 --directed --recorded-teleportation",
                               "--meta-data-rate 0.3 --meta-data-unweighted" })
      runs.run(flags);
    checkHaveSearchesOnAllLevels(runs);
  }

  TEST_CASE("Search oracle: bipartite networks [fast][core][mapeq][oracle]")
  {
    Runs runs(addBipartite);
    for (const char* flags : { "", "--markov-time 2" })
      runs.run(flags);
    CHECK(runs.compared("a move, modules of network"));
  }

  TEST_CASE("Search oracle: the bipartite map equation [fast][core][mapeq][oracle]")
  {
    Runs runs(addBipartite);
    for (const char* flags : { "--bipartite-map-equation", "--bipartite-map-equation --node-type-flipping-rate 0.2", "--bipartite-map-equation --node-type-flipping-rate 0.5" })
      runs.run(flags);
    CHECK(runs.compared("a move, modules of network"));
  }

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  TEST_CASE("Search oracle: the lossy map equation [fast][core][mapeq][oracle]")
  {
    Runs runs(addFirstOrder);
    // The search leaves the step from a node to itself out of the entropy of the next step, and the reference does not
    for (const char* flags : { "--lossy --lambda 0.3 --no-self-links", "--lossy --lambda 0.6 --no-self-links", "--lossy --lambda 0.9 --no-self-links" })
      runs.run(flags);
    CHECK(runs.compared("a move, nodes in a module of network"));
  }
#endif

  TEST_CASE("Search oracle: the entropy correction [fast][core][mapeq][oracle]")
  {
    Runs runs(addFirstOrder);
    for (const char* flags : { "--entropy-corrected", "--entropy-corrected --entropy-correction-strength 3", "--two-level --entropy-corrected", "--directed --entropy-corrected", "--flow-model rawdir --entropy-corrected --entropy-correction-strength 3" })
      runs.run(flags);
    checkHaveSearchesOnAllLevels(runs);
  }

#endif

} // namespace test
} // namespace infomap
