#include "vendor/doctest.h"

#include "Infomap.h"
#include "flow/NetworkFlow.h"
#include "network/StateNetwork.h"
#include "reference/FlowReference.h"
#include "network/MemoryTeleportation.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

// The flow of whole networks, compared with a reference that is written from the definition of each
// flow model (reference/FlowReference.h).
//
// The map equation takes the flow as it is, so a fault in it does not show in any check of a
// codelength. The networks here have what the models treat in their own ways: nodes without
// out-links, without in-links and without any link, self-links, uneven weights, a component of its
// own, states of the same physical node, and layers that overlap in part.

namespace infomap {
namespace test {

  namespace {

    using reference::Flow;
    using reference::LayerPriors;
    using reference::Link;
    using reference::MarkovTime;
    using reference::Matrix;
    using reference::Prior;
    using reference::StateNode;
    using reference::Teleportation;
    using reference::Vector;
    using reference::WalkedNetwork;

    // The same numbers on every platform, which the distributions of the standard library are not
    class Dice {
    public:
      explicit Dice(unsigned int seed) : m_engine(seed) {}
      double roll() { return m_engine() / 4294967296.0; }
      unsigned int below(unsigned int n) { return m_engine() % n; }
      double weight() { return 0.25 + 2 * roll() * roll(); }

    private:
      std::mt19937 m_engine;
    };

    // A network as it is entered, with its nodes numbered from 0
    struct Input {
      std::vector<StateNode> nodes;
      std::vector<Link> links;
      std::vector<Link> interLinks; // Between two layers

      unsigned int numNodes() const { return static_cast<unsigned int>(nodes.size()); }

      unsigned int numPhysicalNodes() const
      {
        std::map<unsigned int, bool> ids;
        for (const StateNode& node : nodes)
          ids[node.physicalId] = true;
        return static_cast<unsigned int>(ids.size());
      }
    };

    constexpr unsigned int numNodesInAll = 20;

    std::vector<Link> randomLinks(Dice& dice)
    {
      std::vector<Link> links;
      for (unsigned int a = 0; a < 16; ++a) {
        for (unsigned int b = 0; b < 16; ++b) {
          const double probability = a == b ? 0.2 : a / 4 == b / 4 ? 0.7
                                                                   : 0.08;
          // The fourth node has no out-links and the tenth no in-links
          if (dice.roll() < probability && a != 3 && b != 9)
            links.push_back({ a, b, dice.weight() });
        }
      }
      // A component of its own, with a node that only links to itself. The last node has no links.
      links.push_back({ 16, 17, 0.5 });
      links.push_back({ 17, 16, 0.25 });
      links.push_back({ 17, 18, 0.75 });
      links.push_back({ 18, 18, 1.5 });
      return links;
    }

    Input firstOrderNetwork(Dice& dice)
    {
      Input input;
      for (unsigned int i = 0; i < numNodesInAll; ++i)
        input.nodes.push_back({ i, 0 });
      input.links = randomLinks(dice);
      return input;
    }

    Input stateNetwork(Dice& dice)
    {
      Input input;
      for (unsigned int i = 0; i < numNodesInAll; ++i)
        input.nodes.push_back({ dice.below(2) == 0 ? i / 2 : i % 7, 0 });
      input.links = randomLinks(dice);
      return input;
    }

    // Three layers of ten physical nodes. The first layer has all of them, and each other one some.
    Input multilayerNetwork(Dice& dice, bool haveSelfLinks)
    {
      Input input;
      for (unsigned int layer = 0; layer < 3; ++layer) {
        for (unsigned int i = 0; i < 10; ++i)
          input.nodes.push_back({ i, layer });
        for (unsigned int a = 0; a < 10; ++a) {
          for (unsigned int b = 0; b < 10; ++b) {
            if ((layer == 1 && (a > 6 || b > 6)) || (layer == 2 && (a < 4 || b < 4)))
              continue;
            const double probability = a == b ? 0.2 : a / 5 == b / 5 ? 0.6
                                                                     : 0.1;
            // Two nodes have no out-links in one layer, but have some in another
            const bool isDangling = (layer == 0 && a == 5) || (layer == 2 && a == 8);
            if (dice.roll() < probability && !isDangling && (a != b || haveSelfLinks))
              input.links.push_back({ 10 * layer + a, 10 * layer + b, dice.weight() });
          }
        }
      }
      return input;
    }

    Input multilayerNetwork(Dice& dice) { return multilayerNetwork(dice, true); }

    // The same, with a way around each layer, but for the nodes there without out-links
    Input connectedMultilayerNetwork(Dice& dice)
    {
      Input input = multilayerNetwork(dice);
      const std::vector<std::vector<unsigned int>> ways = { { 0, 1, 2, 3, 4, 6, 7, 8, 9 }, { 10, 11, 12, 13, 14, 15, 16 }, { 24, 25, 26, 27, 29 } };
      for (const auto& way : ways) {
        for (std::size_t i = 0; i < way.size(); ++i)
          input.links.push_back({ way[i], way[(i + 1) % way.size()], dice.weight() });
      }
      return input;
    }

    Input multilayerNetworkWithInterLinks(Dice& dice)
    {
      Input input = connectedMultilayerNetwork(dice);
      for (unsigned int i = 4; i < 7; ++i) {
        input.interLinks.push_back({ i, 10 + i, dice.weight() });
        input.interLinks.push_back({ 10 + i, i, dice.weight() });
        input.interLinks.push_back({ 10 + i, 20 + i, dice.weight() });
      }
      return input;
    }

    bool isMultilayer(const Input& input) { return input.nodes.back().layer > 0; }

    void addTo(InfomapWrapper& im, const Input& input)
    {
      if (isMultilayer(input)) {
        for (const Link& link : input.links)
          im.addMultilayerIntraLink(1 + input.nodes[link.from].layer, input.nodes[link.from].physicalId, input.nodes[link.to].physicalId, link.weight);
        for (const Link& link : input.interLinks)
          im.addMultilayerInterLink(1 + input.nodes[link.from].layer, input.nodes[link.from].physicalId, 1 + input.nodes[link.to].layer, link.weight);
        return;
      }
      const bool haveStates = input.numPhysicalNodes() < input.numNodes();
      for (unsigned int i = 0; i < input.numNodes(); ++i) {
        if (haveStates)
          im.addStateNode(i, input.nodes[i].physicalId);
        else
          im.addNode(i);
      }
      for (const Link& link : input.links)
        im.addLink(link.from, link.to, link.weight);
    }

    std::vector<Link> withoutSelfLinks(std::vector<Link> links)
    {
      links.erase(std::remove_if(links.begin(), links.end(), [](const Link& link) { return link.from == link.to; }), links.end());
      return links;
    }

    using Model = std::function<Flow(const Input&)>;

    // Keeps the largest difference between the flow of a run and the expected one
    class Comparison {
    public:
      Comparison(const std::string& flags, const Input& input, bool isUndirected)
          : m_input(input), m_isUndirected(isUndirected), m_infomap("--silent --num-trials 1 --no-infomap --num-threads 1 --seed 1 " + flags)
      {
        addTo(m_infomap, input);
        m_infomap.run();
        for (const auto& entry : m_infomap.network().nodes())
          m_nodes.push_back(numberOf(entry.second));
      }

      void compareVisits(const Flow& expected)
      {
        Vector visits(m_input.numNodes(), 0.0); // A run leaves out the nodes that no link in their layer has
        forEachNode([&](unsigned int a, const infomap::NetworkFlow::Node& node) { visits[a] = node.flow; });
        for (unsigned int a = 0; a < m_input.numNodes(); ++a)
          compare("visits", a, a, visits[a], expected.visits[a]);
      }

      void compareSteps(const Flow& expected)
      {
        const unsigned int n = m_input.numNodes();
        Matrix steps(n);
        m_infomap.flow().forEachCodedLink(m_infomap.network(), [&](unsigned int source, unsigned int target, double flow) {
          const unsigned int a = m_nodes[source];
          const unsigned int b = m_nodes[target];
          // A link without direction has the flow of both, and a self-link is only one
          steps(a, b) += m_isUndirected && a != b ? flow / 2 : flow;
          if (m_isUndirected && a != b)
            steps(b, a) += flow / 2;
        });
        for (unsigned int a = 0; a < n; ++a) {
          for (unsigned int b = 0; b < n; ++b)
            compare("steps", a, b, steps(a, b), expected.steps(a, b));
        }
      }

      // The teleportation between the nodes, if it is not a rate from one times a share to the other
      void compareTeleportSteps(const Flow& expected)
      {
        const auto& teleportation = m_infomap.flow().memoryTeleportation;
        const std::size_t n = expected.teleportSteps.size();
        if (n == 0) {
          compare("memory", 0, 0, teleportation == nullptr ? 0.0 : 1.0, 0.0);
          return;
        }
        REQUIRE(teleportation != nullptr);
        const auto& states = teleportation->states();
        // Whether a state of the second physical node remembers the first
        std::set<std::pair<unsigned int, unsigned int>> isRemembered;
        for (unsigned int target = 0; target < n; ++target) {
          for (const auto& memory : teleportation->memoriesOf(target))
            isRemembered.emplace(memory.physicalNode, states[target].physicalNode);
        }
        Matrix steps(n);
        for (unsigned int source = 0; source < n; ++source) {
          for (unsigned int target = 0; target < n; ++target) {
            const unsigned int from = states[source].physicalNode;
            double share = isRemembered.count({ from, states[target].physicalNode }) != 0 ? 0.0 : states[target].weight;
            for (const auto& memory : teleportation->memoriesOf(target))
              share += memory.physicalNode == from ? memory.weight : 0.0;
            steps(m_nodes[source], m_nodes[target]) = states[source].flow * share;
          }
        }
        for (unsigned int a = 0; a < n; ++a) {
          for (unsigned int b = 0; b < n; ++b) {
            // What stays at a node is never coded, and has no link without self-links
            if (a != b)
              compare("teleport steps", a, b, steps(a, b), expected.teleportSteps(a, b));
          }
        }
      }

      // The teleportation, and all that enters and exits each node: what the search starts from
      void compareCrossings(const Flow& expected)
      {
        const bool isTeleportationCoded = !expected.teleports.empty();
        forEachNode([&](unsigned int a, const infomap::NetworkFlow::Node& node) {
          double enter = expected.steps.columnSum(a) - expected.steps(a, a);
          double exit = expected.steps.rowSum(a) - expected.steps(a, a);
          for (unsigned int b = 0; isTeleportationCoded && b < m_input.numNodes(); ++b) {
            if (a == b || !teleportsBetween(a, b))
              continue;
            enter += expected.teleports[b] * expected.landings[a];
            exit += expected.teleports[a] * expected.landings[b];
          }
          for (unsigned int b = 0; b < expected.teleportSteps.size(); ++b) {
            enter += a == b ? 0.0 : expected.teleportSteps(b, a);
            exit += a == b ? 0.0 : expected.teleportSteps(a, b);
          }
          compare("enters", a, a, node.enterFlow, enter);
          compare("exits", a, a, node.exitFlow, exit);
          if (isTeleportationCoded) {
            compare("teleports", a, a, node.teleportFlow, expected.teleports[a]);
            compare("lands", a, a, node.teleportWeight, expected.landings[a]);
          }
        });
      }

      void check() const
      {
        INFO(m_largest.what << " from " << m_largest.from << " to " << m_largest.to << ": the run has " << m_largest.found << ", the reference " << m_largest.expected);
        CHECK(m_largest.difference < 1e-11);
      }

    private:
      struct Difference {
        std::string what = "nothing";
        unsigned int from = 0;
        unsigned int to = 0;
        double found = 0.0;
        double expected = 0.0;
        double difference = 0.0;
      };

      void compare(const char* what, unsigned int from, unsigned int to, double found, double expected)
      {
        const double difference = std::abs(found - expected);
        if (!(difference <= m_largest.difference)) // Or not a number
          m_largest = { what, from, to, found, expected, difference };
      }

      template <typename Fn>
      void forEachNode(Fn&& fn) const
      {
        unsigned int index = 0;
        for (const auto& node : m_infomap.flow().nodes)
          fn(m_nodes[index++], node);
      }

      unsigned int numberOf(const StateNetwork::StateNode& node) const
      {
        return isMultilayer(m_input) ? 10 * (node.layerId - 1) + node.physicalId : node.id;
      }

      bool teleportsBetween(unsigned int a, unsigned int b) const
      {
        return !m_infomap.getConfig().isRegularizedMultilayerFlow() || m_input.nodes[a].layer == m_input.nodes[b].layer;
      }

      const Input& m_input;
      bool m_isUndirected;
      InfomapWrapper m_infomap;
      std::vector<unsigned int> m_nodes; // The number of each node in the run
      Difference m_largest;
    };

    using MakeInput = Input (*)(Dice&);

    void compare(MakeInput makeInput, const std::string& flags, const Model& model, bool isUndirected = false)
    {
      for (unsigned int seed = 1; seed <= 4; ++seed) {
        CAPTURE(flags);
        CAPTURE(seed);
        Dice dice(seed);
        const Input input = makeInput(dice);
        const Flow expected = model(input);
        Comparison comparison(flags, input, isUndirected);
        comparison.compareVisits(expected);
        comparison.compareSteps(expected);
        comparison.compareTeleportSteps(expected);
        comparison.compareCrossings(expected);
        comparison.check();
      }
    }

    WalkedNetwork walked(const Input& input, bool isUndirected) { return { input.numNodes(), input.links, isUndirected }; }

    Flow regularized(const Input& input, const WalkedNetwork& network, bool isUndirected, const Prior& prior)
    {
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
      // Undirected flow walks the links backwards too, against what a state node remembers
      if (!isUndirected && input.numPhysicalNodes() < input.numNodes()) {
        std::vector<unsigned int> physicalIds;
        for (const StateNode& node : input.nodes)
          physicalIds.push_back(node.physicalId);
        return regularizedMemoryFlow(network, physicalIds, prior);
      }
#endif
      (void)isUndirected;
      return regularizedFlow(network, input.numPhysicalNodes(), prior);
    }

  } // namespace

  TEST_CASE("Flow oracle: the flow models [fast][core][flow][oracle]")
  {
    for (const MakeInput makeInput : { firstOrderNetwork, stateNetwork }) {
      compare(makeInput, "", [](const Input& input) { return weightsAsFlow(walked(input, true)); }, true);
      for (const char* model : { "undirdir", "outdirdir", "rawdir" })
        compare(makeInput, std::string("--flow-model ") + model, [](const Input& input) { return weightsAsFlow(walked(input, false)); });

      for (const bool isCoded : { false, true }) {
        for (const bool isToNodes : { false, true }) {
          for (const double rate : { 0.15, 0.6 }) {
            const Teleportation teleportation { rate, isCoded, isToNodes };
            const std::string flags = std::string("--directed --teleportation-probability ") + (rate < 0.5 ? "0.15" : "0.6") + (isCoded ? " --recorded-teleportation" : "") + (isToNodes ? " --to-nodes" : "");
            compare(makeInput, flags, [&](const Input& input) { return directedFlow(walked(input, false).weight, teleportation); });
          }
        }
      }
    }
  }

  TEST_CASE("Flow oracle: regularized [fast][core][flow][oracle]")
  {
    for (const MakeInput makeInput : { firstOrderNetwork, stateNetwork }) {
      for (const bool isUndirected : { true, false }) {
        const std::string flags = isUndirected ? "--regularized" : "--regularized --directed";
        const auto model = [&](const Prior& prior) {
          return [=](const Input& input) { return regularized(input, walked(input, isUndirected), isUndirected, prior); };
        };
        compare(makeInput, flags, model({ 1.0, true }), isUndirected);
        compare(makeInput, flags + " --regularization-strength 0.3", model({ 0.3, true }), isUndirected);
        compare(
            makeInput, flags + " --no-self-links", [&](Input input) {
              input.links = withoutSelfLinks(input.links);
              return model({ 1.0, false })(input);
            },
            isUndirected);
      }
    }
  }

  TEST_CASE("Flow oracle: Markov time [fast][core][flow][oracle]")
  {
    const auto scaled = [](const MarkovTime& markovTime, bool isUndirected, bool isRegularized) {
      return [=](const Input& input) {
        const auto network = walked(input, isUndirected);
        Flow flow = isRegularized ? regularized(input, network, isUndirected, Prior {})
            : isUndirected        ? weightsAsFlow(network)
                                  : directedFlow(network.weight, Teleportation {});
        scaleSteps(flow, markovTime, network.sumDegree, isUndirected);
        return flow;
      };
    };
    const std::vector<std::pair<std::string, MarkovTime>> markovTimes = {
      { "--markov-time 0.6", { 0.6 } },
      { "--markov-time 2.5", { 2.5 } },
      { "--variable-markov-time", { 1.0, true } },
      { "--variable-markov-time --markov-time 0.7", { 0.7, true } },
      { "--variable-markov-time --variable-markov-damping 0", { 1.0, true, 0.0 } },
      { "--variable-markov-time --variable-markov-min-scale 2", { 1.0, true, 1.0, 2.0 } },
    };
    for (const MakeInput makeInput : { firstOrderNetwork, stateNetwork }) {
      for (const auto& markovTime : markovTimes) {
        compare(makeInput, markovTime.first, scaled(markovTime.second, true, false), true);
        compare(makeInput, markovTime.first + " --directed", scaled(markovTime.second, false, false));
        compare(makeInput, markovTime.first + " --regularized", scaled(markovTime.second, true, true), true);
        compare(makeInput, markovTime.first + " --directed --regularized", scaled(markovTime.second, false, true));
      }
    }
  }

  // Without teleportation, as the paper lets it land by the weight of the links in each layer, and
  // Infomap lets it land on all state nodes alike. So the walk has to reach all of them by itself.
  TEST_CASE("Flow oracle: multilayer networks [fast][core][flow][oracle]")
  {
    const std::vector<std::pair<std::string, double>> relaxRates = {
      { "", 0.15 },
      { "--multilayer-relax-rate 0.7", 0.7 },
      { "--multilayer-relax-rate 1", 1.0 },
    };
    // A network without directions has each link both ways, and is then walked as a directed one, as
    // relaxation has a direction
    for (const bool isUndirected : { false, true }) {
      const std::string direction = std::string(isUndirected ? "" : "--directed ") + "--teleportation-probability 0 ";
      const Teleportation none { 0.0 };
      const auto relaxedWith = [&](double relaxRate) {
        return [=](const Input& input) {
          const Matrix weight = walked(input, isUndirected).weight;
          return relaxedFlow(weight, relaxedSteps(weight, input.nodes, relaxRate), none);
        };
      };
      for (const auto& relaxRate : relaxRates) {
        CAPTURE(relaxRate.first);
        compare(connectedMultilayerNetwork, direction + relaxRate.first, relaxedWith(relaxRate.second));
        const auto throughLayers = [&](const Input& input) { return stepThroughLayers(relaxedWith(relaxRate.second)(input), input.nodes); };
        compare(connectedMultilayerNetwork, direction + "--multilayer-relax-to-self " + relaxRate.first, throughLayers);
      }
      // The self-links go when the walk has relaxed, so it still follows those in other layers, which
      // are links between state nodes. That is Infomap's choice.
      compare(connectedMultilayerNetwork, direction + "--no-self-links", [&](const Input& input) {
        Matrix weight = walked(input, isUndirected).weight;
        Matrix steps = relaxedSteps(weight, input.nodes, 0.15);
        for (unsigned int a = 0; a < input.numNodes(); ++a) {
          for (unsigned int b = 0; b < input.numNodes(); ++b)
            weight(a, b) *= 1 - steps(a, a);
          steps(a, a) = 0.0;
        }
        return relaxedFlow(weight, stepProbabilities(steps), none);
      });
      compare(multilayerNetworkWithInterLinks, direction, [&](Input input) {
        if (isUndirected) {
          const auto interLinks = input.interLinks;
          for (const Link& link : interLinks)
            input.interLinks.push_back({ link.to, link.from, link.weight });
        }
        return directedFlow(weightsWithInterLinks(walked(input, isUndirected).weight, input.interLinks), none);
      });
    }
  }

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  TEST_CASE("Flow oracle: regularized multilayer networks [fast][core][flow][oracle]")
  {
    const std::vector<std::pair<std::string, LayerPriors>> settings = {
      { "", {} },
      { "--intra-regularization-strength 0.2", { 0.2, 1.0 } },
      { "--inter-regularization-strength 3", { 1.0, 3.0 } },
      { "--no-self-links", { 1.0, 1.0, false } },
    };
    for (const auto& setting : settings) {
      for (const bool isUndirected : { false, true }) {
        const LayerPriors priors = setting.second;
        const std::string flags = std::string(isUndirected ? "" : "--directed ") + "--regularized " + setting.first;
        const auto model = [&](Input input) {
          if (!priors.haveSelfLinks)
            input.links = withoutSelfLinks(input.links);
          return regularizedMultilayerFlow(walked(input, isUndirected), input.nodes, priors);
        };
        // A self-link counts as one between the layers (#1471)
        compare([](Dice& dice) { return multilayerNetwork(dice, false); }, flags, model);
      }
    }
  }
#endif

} // namespace test
} // namespace infomap
