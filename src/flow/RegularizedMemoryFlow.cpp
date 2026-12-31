/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowWorkspace.h"
#include "FlowModels.h"
#include "FlowLinks.h"
#include "LinkWeightPerNode.h"
#include "../config/Config.h"
#include "../network/StateNetwork.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <tuple>
#include <utility>
#include <vector>

namespace infomap {
namespace flow {

  namespace {

    constexpr unsigned int notFound = std::numeric_limits<unsigned int>::max();

    // The physical nodes of a memory network, and what its state nodes remember. All by position
    // in the vectors of the flow workspace.
    struct MemoryStates {
      MemoryStates(const FlowWorkspace& data, const StateNetwork& network)
          : physicalNode(data.numNodes)
      {
        std::map<unsigned int, unsigned int> indexOf;
        for (const unsigned int id : data.physicalIds(network))
          indexOf.emplace(id, 0);
        for (auto& index : indexOf)
          index.second = numPhysicalNodes++;

        std::vector<bool> hasLinks(data.numNodes, false);
        std::vector<bool> hasInLinks(data.numNodes, false);
        for (const auto& link : data.flowLinks) {
          hasLinks[link.source] = hasLinks[link.target] = true;
          hasInLinks[link.target] = true;
        }
        network.forEachMemoryLink([&](unsigned int source, unsigned int target) {
          memoryLinks.push_back({ data.nodeIndices[source], data.nodeIndices[target], 0.0 });
          hasLinks[memoryLinks.back().target] = true;
          hasInLinks[memoryLinks.back().target] = true;
        });

        unobserved.assign(numPhysicalNodes, notFound);
        numWithoutMemory.assign(numPhysicalNodes, 0);
        withoutMemory.assign(data.numNodes, false);
        data.forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int state) {
          const unsigned int physical = physicalNode[state] = indexOf.at(node.physicalId);
          if (!hasLinks[state] && unobserved[physical] == notFound) {
            unobserved[physical] = state;
          } else if (!hasInLinks[state]) {
            withoutMemory[state] = true;
            ++numWithoutMemory[physical];
          }
        });
      }

      bool isUnobserved(unsigned int state) const { return unobserved[physicalNode[state]] == state; }

      unsigned int numPhysicalNodes = 0;
      std::vector<unsigned int> physicalNode; // of each state
      // The state of each physical node that stands for all its states that the input does not have
      std::vector<unsigned int> unobserved;
      // The other states that no link leads to, so that nothing tells which node they remember
      std::vector<bool> withoutMemory;
      std::vector<unsigned int> numWithoutMemory; // of each physical node
      std::vector<FlowLink> memoryLinks; // of weight 0, that only say what the target remembers
    };

    /**
     * The Bayesian prior of a memory network: a weak link from each state of a physical node j to the
     * state of each physical node k that remembers j. For N physical nodes it has the weight ln(N) / N^2,
     * relative to the mean weight of the links out of j and into k. So a walk can take any step, but
     * never lands in a state that remembers another node than the one it came from.
     *
     * Most of the N^2 states are not in the input. Those of a physical node have the links of the prior
     * only, the same for all of them, so they are one state here and the flow is still exact.
     *
     * A state remembers the node that its in-links come from. If several states of k have links from
     * j, as in a network with longer memory, they share the prior link from j in proportion to the weight
     * from there. What a state without in-links remembers is not known, unless a link of weight 0 tells,
     * and then all nodes are as likely.
     */
    class MemoryPrior {
    public:
      MemoryPrior(const MemoryStates& states, const std::vector<FlowLink>& links, const Config& config)
          : m_states(states)
      {
        const unsigned int N = states.numPhysicalNodes;
        LinkWeightPerNode outLinks(N);
        LinkWeightPerNode inLinks(N);
        double sumWeight = 0.0;
        m_linkWeight.assign(states.physicalNode.size(), 0.0);
        for (const auto& link : links) {
          outLinks.add(states.physicalNode[link.source], link.flow);
          inLinks.add(states.physicalNode[link.target], link.flow);
          m_linkWeight[link.source] += link.flow;
          sumWeight += link.flow;
        }

        std::vector<double> landing = inLinks.means();
        const double sumMeanInWeight = std::accumulate(landing.cbegin(), landing.cend(), 0.0);
        const double averageWeight = links.empty() ? 1.0 : sumWeight / static_cast<double>(links.size());
        const double strength = config.regularizationStrength * std::log(N) / (static_cast<double>(N) * N);
        m_priorWeight = outLinks.means();
        for (auto& weight : m_priorWeight)
          weight *= strength / averageWeight * sumMeanInWeight;
        for (auto& weight : landing)
          weight /= sumMeanInWeight;

        divideLanding(landing, links);
        setRates(config.noSelfLinks);
      }

      double linkRate(unsigned int state) const { return m_linkRate[state]; }
      double teleportationRate(unsigned int state) const { return m_alpha[state]; }
      const std::vector<double>& weightFromAnyNode() const { return m_weightFromAnyNode; }

      // The flow that the prior takes to each state in a step
      void step(const std::vector<double>& flow, std::vector<double>& nextFlow)
      {
        const auto numStates = static_cast<unsigned int>(flow.size());
        m_flowFrom.assign(m_states.numPhysicalNodes, 0.0);
        double sumFlow = 0.0;
        for (unsigned int s = 0; s < numStates; ++s) {
          const double teleportation = m_alpha[s] * flow[s];
          m_flowFrom[m_states.physicalNode[s]] += teleportation;
          sumFlow += teleportation;
        }
        for (unsigned int s = 0; s < numStates; ++s)
          nextFlow[s] = m_weightFromAnyNode[s] * sumFlow - m_weightFromItself[s] * m_alpha[s] * flow[s];
        for (const auto& landing : m_landings)
          nextFlow[landing.state] += landing.weight * m_flowFrom[landing.source];
        // What the observed states take from the unobserved one is all of it if there are no others
        for (const unsigned int s : m_states.unobserved) {
          if (s != notFound)
            nextFlow[s] = std::max(0.0, nextFlow[s]);
        }
      }

      // Group 0 has the weights for flow from any node, and each physical node has a group with what
      // is different for flow from there
      TeleportGroups groups(const std::vector<double>& teleportFlow, const std::vector<unsigned int>& stateOfNode) const
      {
        std::vector<unsigned int> firstLanding(teleportFlow.size() + 1, 0);
        for (const auto& landing : m_landings)
          ++firstLanding[landing.state + 1];
        std::partial_sum(firstLanding.begin(), firstLanding.end(), firstLanding.begin());

        TeleportGroups groups;
        groups.start.reserve(teleportFlow.size() + 1);
        groups.entries.reserve(m_landings.size() + 2 * teleportFlow.size());
        groups.start.push_back(0);
        for (const unsigned int s : stateOfNode) {
          const unsigned int own = m_states.physicalNode[s];
          double weightFromOwn = 0.0;
          groups.entries.push_back({ 0, teleportFlow[s], m_weightFromAnyNode[s] });
          for (unsigned int i = firstLanding[s]; i < firstLanding[s + 1]; ++i) {
            const auto& landing = m_landings[i];
            if (landing.source == own)
              weightFromOwn = landing.weight;
            else
              groups.entries.push_back({ 1 + landing.source, 0.0, landing.weight });
          }
          groups.entries.push_back({ 1 + own, teleportFlow[s], weightFromOwn });
          groups.start.push_back(static_cast<unsigned int>(groups.entries.size()));
        }
        return groups;
      }

    private:
      // How much more, or less, of the prior's flow from the source than from any node lands on a state
      struct Landing {
        unsigned int source; // Physical node
        unsigned int state;
        double weight;
      };

      // Divide what the prior takes to each physical node between its states
      void divideLanding(const std::vector<double>& landing, const std::vector<FlowLink>& links)
      {
        const auto& physicalNode = m_states.physicalNode;
        std::vector<double> restOfNode(landing); // What is left for the states with a known memory
        m_weightFromAnyNode.assign(physicalNode.size(), 0.0);
        for (unsigned int s = 0; s < physicalNode.size(); ++s) {
          if (!m_states.withoutMemory[s])
            continue;
          const unsigned int k = physicalNode[s];
          m_weightFromAnyNode[s] = landing[k] / std::max(m_states.numPhysicalNodes, m_states.numWithoutMemory[k]);
          restOfNode[k] -= m_weightFromAnyNode[s];
        }
        for (unsigned int k = 0; k < m_states.numPhysicalNodes; ++k) {
          restOfNode[k] = std::max(0.0, restOfNode[k]);
          if (m_states.unobserved[k] != notFound)
            m_weightFromAnyNode[m_states.unobserved[k]] = restOfNode[k];
        }

        // The weight of the links from each physical node to each state
        m_landings.reserve(links.size() + m_states.memoryLinks.size());
        for (const auto& link : links)
          m_landings.push_back({ physicalNode[link.source], link.target, link.flow });
        for (const auto& link : m_states.memoryLinks)
          m_landings.push_back({ physicalNode[link.source], link.target, 0.0 });
        std::sort(m_landings.begin(), m_landings.end(), [&](const Landing& a, const Landing& b) {
          return std::tie(physicalNode[a.state], a.source, a.state) < std::tie(physicalNode[b.state], b.source, b.state);
        });
        std::size_t numMerged = 0;
        for (const auto& landingOfLink : m_landings) {
          if (numMerged > 0 && m_landings[numMerged - 1].source == landingOfLink.source && m_landings[numMerged - 1].state == landingOfLink.state)
            m_landings[numMerged - 1].weight += landingOfLink.weight;
          else
            m_landings[numMerged++] = landingOfLink;
        }
        m_landings.resize(numMerged);

        // Those states share what else would go to the unobserved state
        for (std::size_t i = 0; i < numMerged;) {
          const unsigned int source = m_landings[i].source;
          const unsigned int k = physicalNode[m_landings[i].state];
          std::size_t end = i;
          double sumWeight = 0.0;
          for (; end < numMerged && m_landings[end].source == source && physicalNode[m_landings[end].state] == k; ++end)
            sumWeight += m_landings[end].weight;
          const auto numStates = static_cast<double>(end - i);
          for (; i < end; ++i)
            m_landings[i].weight = restOfNode[k] * (sumWeight > 0 ? m_landings[i].weight / sumWeight : 1 / numStates);
          if (m_states.unobserved[k] != notFound)
            m_landings.push_back({ source, m_states.unobserved[k], -restOfNode[k] });
        }
        std::sort(m_landings.begin(), m_landings.end(), [](const Landing& a, const Landing& b) {
          return std::tie(a.state, a.source) < std::tie(b.state, b.source);
        });
      }

      void setRates(bool noSelfLinks)
      {
        const auto numStates = static_cast<unsigned int>(m_linkWeight.size());
        // Without self-links a state has no prior link to itself. That is no such link for an
        // unobserved state, which stands for states that remember different nodes.
        m_weightFromItself.assign(numStates, 0.0);
        if (noSelfLinks) {
          m_weightFromItself = m_weightFromAnyNode;
          for (const auto& landing : m_landings) {
            if (landing.source == m_states.physicalNode[landing.state])
              m_weightFromItself[landing.state] += landing.weight;
          }
          for (const unsigned int s : m_states.unobserved) {
            if (s != notFound)
              m_weightFromItself[s] = 0.0;
          }
        }

        m_alpha.resize(numStates);
        m_linkRate.resize(numStates);
        for (unsigned int s = 0; s < numStates; ++s) {
          const double toOthers = 1 - m_weightFromItself[s];
          const double priorWeight = m_priorWeight[m_states.physicalNode[s]] * toOthers;
          // 1 for a state without links, also at strength 0 where the prior has no weight either
          const double rate = m_linkWeight[s] > 0 ? priorWeight / (m_linkWeight[s] + priorWeight) : 1.0;
          m_linkRate[s] = 1 - rate;
          // The rate if the walk could also land on the state itself. That part is no step, as in
          // the prior of an ordinary network, and the map equation never charges it.
          m_alpha[s] = toOthers > 0 ? rate / toOthers : 0.0;
        }
      }

      const MemoryStates& m_states;
      std::vector<double> m_linkWeight; // out of each state
      std::vector<double> m_priorWeight; // out of each state of each physical node
      std::vector<double> m_weightFromAnyNode;
      std::vector<double> m_weightFromItself; // that is no step
      std::vector<Landing> m_landings;
      std::vector<double> m_alpha;
      std::vector<double> m_linkRate;
      std::vector<double> m_flowFrom; // each physical node in the last step
    };

    // The teleportation in and out of each state as a module of its own
    void setTeleportedEnterExitFlow(FlowWorkspace& data)
    {
      const TeleportGroups& groups = data.teleportGroups;
      std::vector<double> sumFlow;
      std::vector<double> sumWeight;
      for (const auto& entry : groups.entries) {
        if (entry.group >= sumFlow.size()) {
          sumFlow.resize(entry.group + 1, 0.0);
          sumWeight.resize(entry.group + 1, 0.0);
        }
        sumFlow[entry.group] += entry.flow;
        sumWeight[entry.group] += entry.weight;
      }
      data.enterFlow.assign(data.numNodes, 0.0);
      data.exitFlow.assign(data.numNodes, 0.0);
      for (unsigned int i = 0; i < data.numNodes; ++i) {
        double enter = 0.0;
        double exit = 0.0;
        for (const auto& entry : groups.of(i)) {
          enter += (sumFlow[entry.group] - entry.flow) * entry.weight;
          exit += entry.flow * (sumWeight[entry.group] - entry.weight);
        }
        data.enterFlow[data.nodeIndices[i]] = std::max(0.0, enter);
        data.exitFlow[data.nodeIndices[i]] = std::max(0.0, exit);
      }
    }

  } // namespace

  void calcDirectedRegularizedMemoryFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    data.method = "directed regularized flow with memory";
    data.teleportation = "recorded, Bayesian prior to the states that remember the last node";

    const MemoryStates states(data, network);
    MemoryPrior prior(states, data.flowLinks, config);

    ListedLinks { data.flowLinks }.divideBySource(data.sumLinkOutWeight);
    const StepsByTarget steps(data.flowLinks, data.numNodes);
    data.nodeFlow.assign(data.numNodes, 1.0 / data.numNodes);
    std::vector<double> nextFlow(data.numNodes, 0.0);
    data.convergence = iterateToStationaryFlow(config, data.nodeFlow, [&](unsigned int iter) {
      prior.step(data.nodeFlow, nextFlow);
      steps.addStep(nextFlow, [&](double& sum, unsigned int source, double probability) {
        const double flow = prior.linkRate(source) * probability * data.nodeFlow[source];
        sum += flow;
      });
      return data.advanceFlow(nextFlow, data.numNodes, iter, "ranks", 1.0e-4);
    });

    for (auto& link : data.flowLinks)
      link.flow *= prior.linkRate(link.source) * data.nodeFlow[link.source];
    data.nodeTeleportWeights = prior.weightFromAnyNode();
    data.nodeTeleportFlow.resize(data.numNodes);
    for (unsigned int i = 0; i < data.numNodes; ++i)
      data.nodeTeleportFlow[i] = prior.teleportationRate(i) * data.nodeFlow[i];
    data.teleportGroups = prior.groups(data.nodeTeleportFlow, data.nodeIndices);
    setTeleportedEnterExitFlow(data);
  }

} // namespace flow
} // namespace infomap
