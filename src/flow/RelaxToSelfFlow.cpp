/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowIteration.h"
#include "FlowLinks.h"
#include "FlowWorkspace.h"
#include "FlowModels.h"
#include "../config/Config.h"
#include <algorithm>
#include <cstddef>
#include <numeric>
#include <vector>

namespace infomap {
namespace flow {

  namespace {

    // An inter-layer link connects two states of the same physical node
    bool connectsLayers(const FlowLink& link, const std::vector<unsigned int>& physId)
    {
      return physId[link.source] == physId[link.target] && link.source != link.target;
    }

    // Which links connect layers. A walker on one of those comes to the same physical node in another
    // layer, which is no visit, and goes on along the intra-layer links from there in the same step.
    std::vector<char> findInterLayerLinks(const FlowWorkspace& data, const StateNetwork& network)
    {
      const auto physId = data.physicalIds(network);
      std::vector<char> isInterLayer(data.flowLinks.size(), 0);
      std::transform(data.flowLinks.begin(), data.flowLinks.end(), isInterLayer.begin(), [&](const FlowLink& link) { return connectsLayers(link, physId); });
      return isInterLayer;
    }

    std::vector<double> sumIntraLayerLinks(const std::vector<FlowLink>& links, const std::vector<char>& isInterLayer, unsigned int numNodes)
    {
      std::vector<double> intraOutSum(numNodes, 0.0);
      for (std::size_t k = 0; k < links.size(); ++k) {
        if (!isInterLayer[k])
          intraOutSum[links[k].source] += links[k].flow;
      }
      return intraOutSum;
    }

    // Add to y where the walkers that have come to each node from other layers go on to: along its
    // intra-layer links, by their share of intraOutSum.
    //
    // A walker that finds no intra-layer links there stays. The layer had only links from the node to
    // itself, and --no-self-links has left them out.
    void goOnWithinLayers(const std::vector<FlowLink>& links, const std::vector<char>& isInterLayer, const std::vector<double>& intraOutSum, const std::vector<double>& relaxed, std::vector<double>& y)
    {
      for (std::size_t k = 0; k < links.size(); ++k) {
        const auto& link = links[k];
        if (!isInterLayer[k] && intraOutSum[link.source] > 0.0)
          y[link.target] += relaxed[link.source] * link.flow / intraOutSum[link.source];
      }
      for (std::size_t i = 0; i < relaxed.size(); ++i) {
        if (!(intraOutSum[i] > 0.0))
          y[i] += relaxed[i];
      }
    }

    /**
     * One step of the walk of --multilayer-relax-to-self: an ordinary step along an intra-layer link,
     * or one to another layer and on from there. That is the transition of the default model, where
     * every node that relaxes has a link to each of those targets, so the node flow is the same, with
     * far fewer links.
     */
    class RelaxToSelfStep {
    public:
      // The links have their step probability as flow
      RelaxToSelfStep(const std::vector<FlowLink>& links, const std::vector<char>& isInterLayer, unsigned int numNodes)
          : m_links(links), m_isInterLayer(isInterLayer), m_intraOutSum(sumIntraLayerLinks(links, isInterLayer, numNodes)), m_relaxed(numNodes, 0.0)
      {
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
        goOnWithinLayers(m_links, m_isInterLayer, m_intraOutSum, m_relaxed, y);
      }

    private:
      const std::vector<FlowLink>& m_links;
      const std::vector<char>& m_isInterLayer;
      std::vector<double> m_intraOutSum; // Of the step probabilities from each node
      std::vector<double> m_relaxed; // The flow on its way through each node
    };

    // The teleportation lands where it does in the default model: on the nodes by the weight of the
    // links from them, or to them

    // A node has the same out-weight here as in the default model
    void teleportToSources(FlowWorkspace& data)
    {
      for (const auto& link : data.flowLinks)
        data.nodeTeleportWeights[link.source] += link.flow;
      normalize(data.nodeTeleportWeights);
    }

    // The weight of an inter-layer link lands on the intra-layer out-neighbours of its target in the
    // default model, and not on the target itself, unless it has none
    void teleportToTargets(FlowWorkspace& data, const std::vector<char>& isInterLayer)
    {
      std::vector<double> interInWeight(data.numNodes, 0.0);
      for (std::size_t k = 0; k < data.flowLinks.size(); ++k) {
        const auto& link = data.flowLinks[k];
        auto& landed = isInterLayer[k] ? interInWeight : data.nodeTeleportWeights;
        landed[link.target] += link.flow;
      }
      goOnWithinLayers(data.flowLinks, isInterLayer, sumIntraLayerLinks(data.flowLinks, isInterLayer, data.numNodes), interInWeight, data.nodeTeleportWeights);
      normalize(data.nodeTeleportWeights);
    }

  } // namespace

  void calcDirectedRelaxToSelfFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    data.method = "directed multilayer relax-to-self (two-step)";
    data.describeTeleportation(config);

    const auto isInterLayer = findInterLayerLinks(data, network);
    if (config.teleportToNodes)
      data.teleportToNodeWeights(network);
    else if (config.recordedTeleportation)
      teleportToTargets(data, isInterLayer);
    else
      teleportToSources(data);

    ListedLinks links { data.flowLinks };
    links.divideBySource(data.sumLinkOutWeight); // To step probabilities
    RelaxToSelfStep step(data.flowLinks, isInterLayer, data.numNodes);
    std::vector<double> lastFlow(data.numNodes, 0.0);
    double danglingRank = 0.0;
    data.convergence = iterateTeleportingFlow(config, data.nodeFlow, config.teleportationProbability, [&](unsigned int iter, double alpha, double beta) {
      danglingRank = data.startStep(alpha, beta, lastFlow);
      step.addStep(beta, data.nodeFlow, lastFlow);
      return data.advanceFlow(lastFlow, data.numNodes, iter, "flow");
    });

    // An inter-layer link gets the flow that passes it here, and relayInterLayerFlow() puts that on
    // the intra-layer links from its target too
    if (config.recordedTeleportation) {
      links.multiplyBySource(lastFlow, 1.0 - config.teleportationProbability, 1.0);
      return;
    }
    // Take one last step without the teleportation, and record only that
    const double stepFlow = flowOfLastStep(danglingRank);
    data.nodeFlow.assign(data.numNodes, 0.0);
    step.addStep(1.0, lastFlow, data.nodeFlow);
    normalize(data.nodeFlow, stepFlow);
    links.multiplyBySource(lastFlow, 1.0, stepFlow);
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
    std::vector<std::vector<unsigned int>> intraOutLinks(data.numNodes);
    for (unsigned int k = 0; k < data.flowLinks.size(); ++k) {
      if (!connectsLayers(data.flowLinks[k], physId))
        intraOutLinks[data.flowLinks[k].source].push_back(k);
    }

    std::vector<double> relayed(data.flowLinks.size(), 0.0);
    for (const auto& link : data.flowLinks) {
      if (!connectsLayers(link, physId))
        continue;
      const auto& onward = intraOutLinks[link.target];
      const double sumOnward = std::accumulate(onward.begin(), onward.end(), 0.0, [&](double sum, unsigned int k) { return sum + data.flowLinks[k].flow; });
      if (sumOnward <= 0.0)
        continue; // dangling target: leave the inter-layer link as is
      for (const auto k : onward)
        relayed[k] += link.flow * data.flowLinks[k].flow / sumOnward;
    }
    for (std::size_t k = 0; k < data.flowLinks.size(); ++k)
      data.flowLinks[k].flow += relayed[k];
  }

} // namespace flow
} // namespace infomap
