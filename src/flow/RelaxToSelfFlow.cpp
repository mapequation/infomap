/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowWorkspace.h"
#include "FlowModels.h"
#include "../config/Config.h"
#include <algorithm>
#include <cstddef>
#include <vector>

namespace infomap {
namespace flow {

  namespace {

    // An inter-layer link connects two states of the same physical node
    bool connectsLayers(const FlowLink& link, const std::vector<unsigned int>& physId)
    {
      return physId[link.source] == physId[link.target] && link.source != link.target;
    }

    /**
     * One step of the walk of --multilayer-relax-to-self.
     *
     * A walker on an intra-layer link takes an ordinary step. One on an inter-layer link comes to
     * the same physical node in another layer, which is no visit, and goes on along the intra-layer
     * links from there in the same step. That is the transition of the default model, where every
     * node that relaxes has a link to each of those targets, so the node flow is the same, with far
     * fewer links.
     *
     * A walker that finds no intra-layer links there stays. The layer had only links from the node to
     * itself, and --no-self-links has left them out.
     */
    class RelaxToSelfStep {
    public:
      // The links have their step probability as flow
      RelaxToSelfStep(const std::vector<FlowLink>& links, const std::vector<char>& isInterLayer, unsigned int numNodes)
          : m_links(links), m_isInterLayer(isInterLayer), m_intraOutSum(numNodes, 0.0), m_relaxed(numNodes, 0.0)
      {
        for (std::size_t k = 0; k < links.size(); ++k) {
          if (!isInterLayer[k])
            m_intraOutSum[links[k].source] += links[k].flow;
        }
      }

      // Add beta times the flow after a step from x to y
      void addStep(double beta, const std::vector<double>& x, std::vector<double>& y)
      {
        std::fill(m_relaxed.begin(), m_relaxed.end(), 0.0);
        for (std::size_t k = 0; k < m_links.size(); ++k) {
          const auto& link = m_links[k];
          auto& arrived = m_isInterLayer[k] ? m_relaxed : y;
          arrived[link.target] += beta * link.flow * x[link.source];
        }
        for (std::size_t k = 0; k < m_links.size(); ++k) {
          const auto& link = m_links[k];
          if (!m_isInterLayer[k] && m_intraOutSum[link.source] > 0.0)
            y[link.target] += m_relaxed[link.source] * link.flow / m_intraOutSum[link.source];
        }
        for (std::size_t i = 0; i < m_relaxed.size(); ++i) {
          if (!(m_intraOutSum[i] > 0.0))
            y[i] += m_relaxed[i];
        }
      }

    private:
      const std::vector<FlowLink>& m_links;
      const std::vector<char>& m_isInterLayer;
      std::vector<double> m_intraOutSum; // Of the step probabilities from each node
      std::vector<double> m_relaxed; // The flow on its way through each node
    };

    // Lets the teleportation land where it does in the default model: on the nodes by the weight of
    // the links from them, or to them
    void teleportToRelaxingLinks(FlowWorkspace& data, const std::vector<char>& isInterLayer, bool toTargets)
    {
      if (!toTargets) {
        // A node has the same out-weight here as in the default model
        for (const auto& link : data.flowLinks) {
          data.nodeTeleportWeights[link.source] += link.flow;
        }
        normalize(data.nodeTeleportWeights);
        return;
      }

      // The weight of an inter-layer link lands on the intra-layer out-neighbours of its target in
      // the default model, and not on the target itself, unless it has none
      std::vector<double> intraOutWeight(data.numNodes, 0.0);
      std::vector<double> interInWeight(data.numNodes, 0.0);
      for (std::size_t k = 0; k < data.flowLinks.size(); ++k) {
        const auto& link = data.flowLinks[k];
        if (isInterLayer[k]) {
          interInWeight[link.target] += link.flow;
        } else {
          intraOutWeight[link.source] += link.flow;
          data.nodeTeleportWeights[link.target] += link.flow;
        }
      }
      for (std::size_t k = 0; k < data.flowLinks.size(); ++k) {
        const auto& link = data.flowLinks[k];
        if (!isInterLayer[k] && intraOutWeight[link.source] > 0.0)
          data.nodeTeleportWeights[link.target] += interInWeight[link.source] * link.flow / intraOutWeight[link.source];
      }
      for (std::size_t i = 0; i < interInWeight.size(); ++i) {
        if (!(intraOutWeight[i] > 0.0))
          data.nodeTeleportWeights[i] += interInWeight[i];
      }
      normalize(data.nodeTeleportWeights);
    }

  } // namespace

  void calcDirectedRelaxToSelfFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config) noexcept
  {
    data.method = "directed multilayer relax-to-self (two-step)";
    data.describeTeleportation(config);

    std::vector<char> isInterLayer(data.flowLinks.size(), 0);
    {
      const auto physId = data.physicalIds(network);
      std::transform(data.flowLinks.begin(), data.flowLinks.end(), isInterLayer.begin(), [&](const FlowLink& link) { return connectsLayers(link, physId); });
    }

    if (config.teleportToNodes)
      data.teleportToNodeWeights(network);
    else
      teleportToRelaxingLinks(data, isInterLayer, config.recordedTeleportation);

    ListedLinks { data.flowLinks }.divideBySource(data.sumLinkOutWeight);
    RelaxToSelfStep step(data.flowLinks, isInterLayer, data.numNodes);

    std::vector<double> nextFlow(data.numNodes, 0.0);
    double danglingRank = 0.0;
    const auto iteration = [&](unsigned int iter, const double alpha, const double beta) {
      danglingRank = data.accumulateDanglingRank();
      const auto teleportationFlow = alpha + beta * danglingRank;
      std::transform(data.nodeTeleportWeights.begin(), data.nodeTeleportWeights.end(), nextFlow.begin(), [&](double weight) { return teleportationFlow * weight; });
      step.addStep(beta, data.nodeFlow, nextFlow);
      return data.advanceFlow(nextFlow, data.numNodes, iter, "flow");
    };
    data.convergence = iterateTeleportingFlow(config, data.nodeFlow, config.teleportationProbability, iteration);

    double sumNodeRank = 1.0;
    double beta = 1.0 - config.teleportationProbability;
    if (!config.recordedTeleportation) {
      // Take one last step without teleportation
      sumNodeRank = 1.0 - danglingRank;
      data.nodeFlow.assign(data.numNodes, 0.0);
      step.addStep(1.0, nextFlow, data.nodeFlow);
      if (sumNodeRank > 0.0)
        normalize(data.nodeFlow, sumNodeRank);
      beta = 1.0;
    }

    // From step probability to flow. An inter-layer link gets the flow that passes it here, and
    // relayInterLayerFlow() puts that on the intra-layer links from its target too.
    for (auto& link : data.flowLinks) {
      link.flow *= beta * nextFlow[link.source] / sumNodeRank;
    }
  }

  // Link flow for --multilayer-relax-to-self. calcDirectedRelaxToSelfFlow gave the
  // nodes spread's flow with a two-step walk; the links get the matching two-step
  // (Markov-time-2) treatment so module-exit flows -- and thus the codelength -- match
  // spread. The relax flow from (i,n) crosses to layer j via the inter-layer link
  // (i,n)->(j,n) and then continues along (j,n)'s intra-layer out-links, so keep BOTH:
  // the inter-layer link keeps its own flow (the layer switch, charged to (i,n)'s
  // module when a node's copies are split across modules), and that flow is also
  // relayed onto (j,n)'s intra out-links (the onward step, charged within the target
  // layer). The codelength depends only on node flows and module-exit flows, so the
  // extra within-module relay volume is harmless. This is exact when (j,n) is
  // co-modular with its target-layer neighbours -- always for coherent partitions, and
  // for simple overlaps (e.g. one node shared between two layer-local communities). It
  // is approximate only when those neighbours are cross-community (the relay then
  // charges a second crossing the one-hop spread model does not); reproducing that
  // exactly would need spread's O(L^2*k) links. (Same Markov-time-2 idea as in
  // adjustBipartiteFlow().) Multilayer input only: on a state network a link between
  // two states of one physical node is not a layer switch, and relaying its flow would give
  // modules negative enter flow under --regularized.
  void relayInterLayerFlow(FlowWorkspace& data, const StateNetwork& network)
  {
    const auto physId = data.physicalIds(network);
    std::vector<std::vector<unsigned int>> outLinks(data.numNodes);
    for (unsigned int k = 0; k < data.flowLinks.size(); ++k) {
      outLinks[data.flowLinks[k].source].push_back(k);
    }
    std::vector<double> delta(data.flowLinks.size(), 0.0);
    for (unsigned int k = 0; k < data.flowLinks.size(); ++k) {
      const auto& link = data.flowLinks[k];
      if (!connectsLayers(link, physId)) {
        continue;
      }
      const unsigned int t = link.target;
      double sumIntra = 0.0;
      for (const auto l : outLinks[t]) {
        if (physId[data.flowLinks[l].target] != physId[t]) {
          sumIntra += data.flowLinks[l].flow;
        }
      }
      if (sumIntra <= 0.0) {
        continue; // dangling target: leave the inter-layer link as is
      }
      const double f = link.flow;
      for (const auto l : outLinks[t]) {
        if (physId[data.flowLinks[l].target] != physId[t]) {
          delta[l] += f * data.flowLinks[l].flow / sumIntra;
        }
      }
      // The inter-layer link keeps its own flow (the layer switch); it is not dropped.
    }
    for (unsigned int k = 0; k < data.flowLinks.size(); ++k) {
      data.flowLinks[k].flow += delta[k];
    }
  }

} // namespace flow
} // namespace infomap
