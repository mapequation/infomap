/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowIteration.h"
#include "FlowWorkspace.h"
#include "FlowCorrection.h"
#include "FlowModels.h"
#include "FlowLinks.h"
#include "LinkWeightPerNode.h"
#include "../config/Config.h"
#include "../network/MemoryTeleportation.h"
#include "../network/StateNetwork.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <memory>
#include <numeric>
#include <tuple>
#include <utility>
#include <vector>

namespace infomap {
namespace flow {

  namespace {

    /**
     * The Bayesian prior of a memory network: a weak link from each state of a physical node j to each
     * physical node k. For N physical nodes it has the weight ln(N) / N^2 for each of the N states that
     * j can have, relative to the mean weight of the links out of j and into k.
     *
     * It leads to the state of k that remembers j, as an observed link does. A state remembers the node
     * that its in-links come from. If several states of k have links from j, as in a network with longer
     * memory, they share the prior link in proportion to the weight from there. If the network has no
     * such state, the memory is broken: the prior is as likely to lead to any state that k has. The walk
     * can then go on along observed links, which it could not from a state that is not in the data.
     */
    class MemoryPrior {
    public:
      MemoryPrior(const FlowWorkspace& data, const StateNetwork& network, const Config& config)
          : m_physicalNode(data.numNodes)
      {
        std::map<unsigned int, unsigned int> indexOf;
        for (const unsigned int id : data.physicalIds(network))
          indexOf.emplace(id, 0);
        for (auto& index : indexOf)
          index.second = m_numPhysicalNodes++;
        m_numStates.assign(m_numPhysicalNodes, 0);
        data.forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int state) {
          m_physicalNode[state] = indexOf.at(node.physicalId);
          ++m_numStates[m_physicalNode[state]];
        });

        setWeights(data.flowLinks, config);
        setMemory(data.flowLinks);
        setRates(config.noSelfLinks);
      }

      double linkRate(unsigned int state) const { return m_linkRate[state]; }
      const std::vector<double>& linkRates() const { return m_linkRate; }
      double teleportationRate(unsigned int state) const { return m_alpha[state]; }
      // The share of what the prior takes from a node that the state does not remember
      double weightWithoutMemory(unsigned int state) const { return m_landing[m_physicalNode[state]] / m_numStates[m_physicalNode[state]]; }

      // The flow that the prior takes to each state in a step
      void step(const std::vector<double>& flow, std::vector<double>& nextFlow)
      {
        const auto numStates = static_cast<unsigned int>(flow.size());
        m_flowFrom.assign(m_numPhysicalNodes, 0.0);
        double sumFlow = 0.0;
        for (unsigned int s = 0; s < numStates; ++s) {
          const double teleportation = m_alpha[s] * flow[s];
          m_flowFrom[m_physicalNode[s]] += teleportation;
          sumFlow += teleportation;
        }
        m_flowWithoutMemory.assign(m_numPhysicalNodes, sumFlow);
        for (const auto& pair : m_pairs)
          m_flowWithoutMemory[pair.target] -= m_flowFrom[pair.source];
        for (unsigned int s = 0; s < numStates; ++s)
          nextFlow[s] = weightWithoutMemory(s) * std::max(0.0, m_flowWithoutMemory[m_physicalNode[s]]) - m_weightFromItself[s] * m_alpha[s] * flow[s];
        for (const auto& memory : m_memories)
          nextFlow[memory.state] += memory.weight * m_flowFrom[memory.source];
        for (double& next : nextFlow)
          next = std::max(0.0, next);
      }

      // The same for the search, given the flow that each state teleports away. The states are put in that order.
      std::shared_ptr<const MemoryTeleportation> teleportation(const std::vector<double>& teleportFlow, const std::vector<unsigned int>& stateOfNode) const
      {
        std::vector<unsigned int> firstMemory(teleportFlow.size() + 1, 0);
        for (const auto& memory : m_memories)
          ++firstMemory[memory.state + 1];
        std::partial_sum(firstMemory.begin(), firstMemory.end(), firstMemory.begin());

        std::vector<MemoryTeleportation::State> states;
        std::vector<unsigned int> memoryStart;
        std::vector<MemoryTeleportation::Memory> memories;
        states.reserve(stateOfNode.size());
        memoryStart.reserve(stateOfNode.size() + 1);
        memoryStart.push_back(0);
        memories.reserve(m_memories.size());
        for (const unsigned int s : stateOfNode) {
          states.push_back({ m_physicalNode[s], teleportFlow[s], weightWithoutMemory(s) });
          for (unsigned int i = firstMemory[s]; i < firstMemory[s + 1]; ++i)
            memories.push_back({ m_memories[i].source, m_memories[i].weight });
          memoryStart.push_back(static_cast<unsigned int>(memories.size()));
        }
        return std::make_shared<const MemoryTeleportation>(m_numPhysicalNodes, std::move(states), std::move(memoryStart), std::move(memories));
      }

    private:
      // Two physical nodes where a state of the target remembers the source
      struct Pair {
        unsigned int source;
        unsigned int target;
      };

      // The share of the prior's flow from a physical node that lands on a state that remembers it
      struct Memory {
        unsigned int source;
        unsigned int state;
        double weight;
      };

      void setWeights(const std::vector<FlowLink>& links, const Config& config)
      {
        const auto N = static_cast<double>(m_numPhysicalNodes);
        LinkWeightPerNode outLinks(m_numPhysicalNodes);
        LinkWeightPerNode inLinks(m_numPhysicalNodes);
        double sumWeight = 0.0;
        m_linkWeight.assign(m_physicalNode.size(), 0.0);
        for (const auto& link : links) {
          outLinks.add(m_physicalNode[link.source], link.flow);
          inLinks.add(m_physicalNode[link.target], link.flow);
          m_linkWeight[link.source] += link.flow;
          sumWeight += link.flow;
        }

        m_landing = inLinks.means();
        const double sumMeanInWeight = std::accumulate(m_landing.cbegin(), m_landing.cend(), 0.0);
        const double averageWeight = links.empty() ? 1.0 : sumWeight / static_cast<double>(links.size());
        const double strength = config.regularizationStrength * std::log(N) / (N * N);
        m_priorWeight = outLinks.means();
        for (auto& weight : m_priorWeight)
          weight *= strength / averageWeight * sumMeanInWeight;
        for (auto& weight : m_landing)
          weight /= sumMeanInWeight;
      }

      void setMemory(const std::vector<FlowLink>& links)
      {
        m_memories.reserve(links.size());
        for (const auto& link : links)
          m_memories.push_back({ m_physicalNode[link.source], link.target, link.flow });
        std::sort(m_memories.begin(), m_memories.end(), [&](const Memory& a, const Memory& b) {
          return std::tie(m_physicalNode[a.state], a.source, a.state) < std::tie(m_physicalNode[b.state], b.source, b.state);
        });
        std::size_t numMemories = 0;
        for (const auto& memory : m_memories) {
          if (numMemories > 0 && m_memories[numMemories - 1].source == memory.source && m_memories[numMemories - 1].state == memory.state)
            m_memories[numMemories - 1].weight += memory.weight;
          else
            m_memories[numMemories++] = memory;
        }
        m_memories.resize(numMemories);

        for (std::size_t i = 0; i < numMemories;) {
          const Pair pair { m_memories[i].source, m_physicalNode[m_memories[i].state] };
          std::size_t end = i;
          double sumWeight = 0.0;
          for (; end < numMemories && m_memories[end].source == pair.source && m_physicalNode[m_memories[end].state] == pair.target; ++end)
            sumWeight += m_memories[end].weight;
          for (; i < end; ++i)
            m_memories[i].weight *= m_landing[pair.target] / sumWeight;
          m_pairs.push_back(pair);
        }
        std::sort(m_memories.begin(), m_memories.end(), [](const Memory& a, const Memory& b) {
          return std::tie(a.state, a.source) < std::tie(b.state, b.source);
        });
      }

      void setRates(bool noSelfLinks)
      {
        const auto numStates = static_cast<unsigned int>(m_linkWeight.size());
        // Without self-links a state has no prior link to itself
        m_weightFromItself.assign(numStates, 0.0);
        if (noSelfLinks) {
          std::vector<bool> isRemembered(m_numPhysicalNodes, false); // By a state of the node itself
          for (const auto& pair : m_pairs) {
            if (pair.source == pair.target)
              isRemembered[pair.source] = true;
          }
          for (unsigned int s = 0; s < numStates; ++s) {
            if (!isRemembered[m_physicalNode[s]])
              m_weightFromItself[s] = weightWithoutMemory(s);
          }
          for (const auto& memory : m_memories) {
            if (memory.source == m_physicalNode[memory.state])
              m_weightFromItself[memory.state] = memory.weight;
          }
        }

        m_alpha.resize(numStates);
        m_linkRate.resize(numStates);
        for (unsigned int s = 0; s < numStates; ++s) {
          const double toOthers = 1 - m_weightFromItself[s];
          const double priorWeight = m_priorWeight[m_physicalNode[s]] * toOthers;
          // 1 for a state without links, also at strength 0 where the prior has no weight either
          const double rate = m_linkWeight[s] > 0 ? priorWeight / (m_linkWeight[s] + priorWeight) : 1.0;
          m_linkRate[s] = 1 - rate;
          // The rate if the walk could also land on the state itself. That part is no step, as in
          // the prior of an ordinary network, and the map equation never charges it.
          m_alpha[s] = toOthers > 0 ? rate / toOthers : 0.0;
        }
      }

      // By position in the vectors of the flow workspace, as all states here
      std::vector<unsigned int> m_physicalNode; // of each state, numbered from 0
      unsigned int m_numPhysicalNodes = 0;
      std::vector<unsigned int> m_numStates; // of each physical node
      std::vector<double> m_linkWeight; // out of each state
      std::vector<double> m_priorWeight; // out of each state of each physical node
      std::vector<double> m_landing; // The share of the prior's flow that lands on each physical node
      std::vector<Memory> m_memories;
      std::vector<Pair> m_pairs;
      std::vector<double> m_weightFromItself; // that is no step
      std::vector<double> m_alpha;
      std::vector<double> m_linkRate;
      std::vector<double> m_flowFrom; // each physical node in the last step
      std::vector<double> m_flowWithoutMemory; // to each physical node in the last step
    };

    // The teleportation in and out of each state as a module of its own
    void setTeleportedEnterExitFlow(FlowWorkspace& data)
    {
      data.enterFlow.assign(data.numNodes, 0.0);
      data.exitFlow.assign(data.numNodes, 0.0);
      MemoryTeleportation::Parts parts;
      for (unsigned int i = 0; i < data.numNodes; ++i) {
        parts.clear();
        data.memoryTeleportation->addParts(i, parts);
        MemoryTeleportation::sumParts(parts);
        data.memoryTeleportation->addEnterExitFlow(parts, data.enterFlow[data.nodeIndices[i]], data.exitFlow[data.nodeIndices[i]]);
      }
    }

  } // namespace

  void calcDirectedRegularizedMemoryFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    data.method = "directed regularized flow with memory";
    data.teleportation = "recorded, Bayesian prior to the states that remember the last node";

    MemoryPrior prior(data, network, config);

    ListedLinks { data.flowLinks }.divideBySource(data.sumLinkOutWeight);
    const StepsByTarget steps(data.flowLinks, data.numNodes);
    data.nodeFlow.assign(data.numNodes, 1.0 / data.numNodes);
    std::vector<double> nextFlow(data.numNodes, 0.0);
    const auto step = [&](unsigned int iter) {
      prior.step(data.nodeFlow, nextFlow);
      steps.addStep(nextFlow, [&](double& sum, unsigned int source, double probability) {
        const double flow = prior.linkRate(source) * probability * data.nodeFlow[source];
        sum += flow;
      });
      return data.advanceFlow(nextFlow, data.numNodes, iter, "ranks", 1.0e-4);
    };
    // The prior is weak in a large network, and a walk that follows its links until it teleports
    // stays long where it is. Without a prior it never teleports from a state that has links.
    if (config.regularizationStrength > 0) {
      FlowCorrection correction(data.flowLinks, prior.linkRates());
      data.convergence = iterateToStationaryFlow(config, data.nodeFlow, step, [&](const std::vector<double>& before, std::vector<double>& flow) { correction.correct(before, flow); });
    } else {
      data.convergence = iterateToStationaryFlow(config, data.nodeFlow, step);
    }

    for (auto& link : data.flowLinks)
      link.flow *= prior.linkRate(link.source) * data.nodeFlow[link.source];
    data.nodeTeleportWeights.resize(data.numNodes);
    data.nodeTeleportFlow.resize(data.numNodes);
    for (unsigned int i = 0; i < data.numNodes; ++i) {
      data.nodeTeleportWeights[i] = prior.weightWithoutMemory(i);
      data.nodeTeleportFlow[i] = prior.teleportationRate(i) * data.nodeFlow[i];
    }
    data.memoryTeleportation = prior.teleportation(data.nodeTeleportFlow, data.nodeIndices);
    setTeleportedEnterExitFlow(data);
  }

} // namespace flow
} // namespace infomap
