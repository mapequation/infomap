/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCalculator.h"
#include "FlowCalculatorLinks.h"
#include "../network/StateNetwork.h"
#include "../io/Config.h"
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

namespace infomap {

using detail::iterateTeleportingFlow;
using detail::ListedLinks;
using detail::normalize;

namespace {

  // An inter-layer link connects two states of the same physical node
  bool connectsLayers(const detail::FlowLink& link, const std::vector<unsigned int>& physId)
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
   */
  class RelaxToSelfStep {
  public:
    // The links have their step probability as flow
    RelaxToSelfStep(const std::vector<detail::FlowLink>& links, const std::vector<char>& isInterLayer, unsigned int numNodes)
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
    }

  private:
    const std::vector<detail::FlowLink>& m_links;
    const std::vector<char>& m_isInterLayer;
    std::vector<double> m_intraOutSum; // Of the step probabilities from each node
    std::vector<double> m_relaxed; // The flow on its way through each node
  };

} // namespace

void FlowCalculator::calcDirectedRelaxToSelfFlow(const StateNetwork& network, const Config& config) noexcept
{
  m_flowMethod = "directed multilayer relax-to-self (two-step)";
  describeTeleportation(config);

  std::vector<char> isInterLayer(flowLinks.size(), 0);
  {
    const auto physId = physicalIds(network);
    std::transform(flowLinks.begin(), flowLinks.end(), isInterLayer.begin(), [&](const FlowLink& link) { return connectsLayers(link, physId); });
  }

  if (config.teleportToNodes)
    teleportToNodeWeights(network);
  else
    teleportToRelaxingLinks(isInterLayer, config.recordedTeleportation);

  ListedLinks { flowLinks }.divideBySource(sumLinkOutWeight);
  RelaxToSelfStep step(flowLinks, isInterLayer, numNodes);

  std::vector<double> nextFlow(numNodes, 0.0);
  double danglingRank = 0.0;
  const auto iteration = [&](unsigned int iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nextFlow[i] = teleportationFlow * nodeTeleportWeights[i];
    }
    step.addStep(beta, nodeFlow, nextFlow);
    return advanceFlow(nextFlow, numNodes, iter, "flow");
  };
  recordIteration(iterateTeleportingFlow(config, nodeFlow, config.teleportationProbability, iteration));

  double sumNodeRank = 1.0;
  double beta = 1.0 - config.teleportationProbability;
  if (!config.recordedTeleportation) {
    // Take one last step without teleportation
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);
    step.addStep(1.0, nextFlow, nodeFlow);
    if (sumNodeRank > 0.0)
      normalize(nodeFlow, sumNodeRank);
    beta = 1.0;
  }

  // From step probability to flow. An inter-layer link gets the flow that passes it here, and
  // relayInterLayerFlow() puts that on the intra-layer links from its target too.
  for (auto& link : flowLinks) {
    link.flow *= beta * nextFlow[link.source] / sumNodeRank;
  }
}

void FlowCalculator::teleportToRelaxingLinks(const std::vector<char>& isInterLayer, bool toTargets)
{
  if (!toTargets) {
    // A node has the same out-weight here as in the default model
    for (const auto& link : flowLinks) {
      nodeTeleportWeights[link.source] += link.flow;
    }
    normalize(nodeTeleportWeights);
    return;
  }

  // The weight of an inter-layer link lands on the intra-layer out-neighbours of its target in
  // the default model, and not on the target itself
  std::vector<double> intraOutWeight(numNodes, 0.0);
  std::vector<double> interInWeight(numNodes, 0.0);
  for (std::size_t k = 0; k < flowLinks.size(); ++k) {
    const auto& link = flowLinks[k];
    if (isInterLayer[k]) {
      interInWeight[link.target] += link.flow;
    } else {
      intraOutWeight[link.source] += link.flow;
      nodeTeleportWeights[link.target] += link.flow;
    }
  }
  for (std::size_t k = 0; k < flowLinks.size(); ++k) {
    const auto& link = flowLinks[k];
    if (!isInterLayer[k] && intraOutWeight[link.source] > 0.0)
      nodeTeleportWeights[link.target] += interInWeight[link.source] * link.flow / intraOutWeight[link.source];
  }
  normalize(nodeTeleportWeights);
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
void FlowCalculator::relayInterLayerFlow(const StateNetwork& network)
{
  const auto physId = physicalIds(network);
  std::vector<std::vector<unsigned int>> outLinks(numNodes);
  for (unsigned int k = 0; k < flowLinks.size(); ++k) {
    outLinks[flowLinks[k].source].push_back(k);
  }
  std::vector<double> delta(flowLinks.size(), 0.0);
  for (unsigned int k = 0; k < flowLinks.size(); ++k) {
    const auto& link = flowLinks[k];
    if (!connectsLayers(link, physId)) {
      continue;
    }
    const unsigned int t = link.target;
    double sumIntra = 0.0;
    for (const auto l : outLinks[t]) {
      if (physId[flowLinks[l].target] != physId[t]) {
        sumIntra += flowLinks[l].flow;
      }
    }
    if (sumIntra <= 0.0) {
      continue; // dangling target: leave the inter-layer link as is
    }
    const double f = link.flow;
    for (const auto l : outLinks[t]) {
      if (physId[flowLinks[l].target] != physId[t]) {
        delta[l] += f * flowLinks[l].flow / sumIntra;
      }
    }
    // The inter-layer link keeps its own flow (the layer switch); it is not dropped.
  }
  for (unsigned int k = 0; k < flowLinks.size(); ++k) {
    flowLinks[k].flow += delta[k];
  }
}

void FlowCalculator::calcDirectedBipartiteFlow(const StateNetwork& network, const Config& config) noexcept
{
  m_flowMethod = "directed bipartite links";
  describeTeleportation(config);
  teleportToPrimaryNodes(network, config);
  nodeFlow = nodeTeleportWeights;
  ListedLinks { flowLinks }.divideBySource(sumLinkOutWeight);

  // The links from the primary nodes come first, and then those from the features. A step of the
  // walk is one of each, so that it starts and ends among the primary nodes.
  const auto firstFeatureLink = std::next(begin(flowLinks), bipartiteLinkStartIndex);
  const auto addStepToFeatures = [&](double beta, std::vector<double>& flow) {
    for (auto link = begin(flowLinks); link != firstFeatureLink; ++link) {
      flow[link->target] += beta * link->flow * flow[link->source];
    }
  };
  const auto addStepFromFeatures = [&](const std::vector<double>& flow, std::vector<double>& next) {
    for (auto link = firstFeatureLink; link != end(flowLinks); ++link) {
      next[link->target] += link->flow * flow[link->source];
    }
  };

  std::vector<double> nextFlow(numNodes, 0.0);
  double danglingRank = 0.0;
  const auto iteration = [&](unsigned int iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < bipartiteStartIndex; ++i) {
      nextFlow[i] = teleportationFlow * nodeTeleportWeights[i];
    }
    std::fill(nextFlow.begin() + bipartiteStartIndex, nextFlow.end(), 0.0);
    addStepToFeatures(beta, nodeFlow);

    // The flow that reaches a feature without links back teleports, as from a dangling
    // primary node. The dangling rank above does not cover it, as feature flow is 0
    // between iterations.
    double danglingFeatureFlow = 0.0;
    for (const auto i : danglingIndices) {
      if (i >= bipartiteStartIndex) {
        danglingFeatureFlow += nodeFlow[i];
      }
    }
    for (unsigned int i = 0; i < bipartiteStartIndex; ++i) {
      nextFlow[i] += danglingFeatureFlow * nodeTeleportWeights[i];
    }

    addStepFromFeatures(nodeFlow, nextFlow);
    return advanceFlow(nextFlow, bipartiteStartIndex, iter, "ranks");
  };
  recordIteration(iterateTeleportingFlow(config, nodeFlow, config.teleportationProbability, iteration));

  // Each iteration ends without flow on the features, but the links from them need it below
  const double beta = config.recordedTeleportation ? 1.0 - config.teleportationProbability : 1.0;
  addStepToFeatures(beta, nextFlow);

  double sumNodeRank = 1.0;
  if (!config.recordedTeleportation) {
    // Take one last step without teleportation. The flow that stops at a dangling node never
    // reaches the primary side, so the sum is less than 1 when there is one.
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);
    addStepFromFeatures(nextFlow, nodeFlow);
    normalize(nodeFlow);
  }

  // From step probability to flow. The flow of the features has the factor beta already.
  for (auto link = begin(flowLinks); link != end(flowLinks); ++link) {
    const auto isPrimarySide = link < firstFeatureLink;
    link->flow *= (isPrimarySide ? beta : 1.0) * nextFlow[link->source] / sumNodeRank;
  }
}

void FlowCalculator::teleportToPrimaryNodes(const StateNetwork& network, const Config& config)
{
  if (config.teleportToNodes) {
    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
      if (nodeIndex < bipartiteStartIndex)
        nodeTeleportWeights[nodeIndex] = node.weight;
    });
  } else if (config.recordedTeleportation) {
    // In proportion to the weight of the links from features to the node
    for (std::size_t k = bipartiteLinkStartIndex; k < flowLinks.size(); ++k) {
      nodeTeleportWeights[flowLinks[k].target] += flowLinks[k].flow;
    }
  } else {
    // In proportion to the weight of the links from the node
    for (std::size_t k = 0; k < bipartiteLinkStartIndex; ++k) {
      nodeTeleportWeights[flowLinks[k].source] += flowLinks[k].flow;
    }
  }
  normalize(nodeTeleportWeights);
}

// TODO: Skip bipartite flow adjustment for directed / rawdir / .. ?
bool FlowCalculator::adjustBipartiteFlow(const Config& config)
{
  addFlowNote("Using bipartite links");

  if (!config.skipAdjustBipartiteFlow && !config.bipartiteTeleportation) {
    // A node that is not coded has no visit rate, and therefore no teleportation into it
    // either. The enter/exit flow rests on a node's self-teleportation teleFlow * weight
    // being part of its flow: without clearing both, the subtraction below zero leaves
    // the modules of feature nodes with negative enter flow.
    const auto uncode = [this](unsigned int nodeIndex) {
      nodeFlow[nodeIndex] = 0.0;
      if (!nodeTeleportFlow.empty())
        nodeTeleportFlow[nodeIndex] = 0.0;
      if (!nodeTeleportWeights.empty())
        nodeTeleportWeights[nodeIndex] = 0.0;
    };

    // Only links between ordinary nodes and feature nodes in bipartite network
    // Don't code feature nodes -> distribute all flow from those to ordinary nodes
    for (auto& link : flowLinks) {
      auto sourceIsFeature = link.source >= bipartiteStartIndex;

      if (sourceIsFeature) {
        nodeFlow[link.target] += link.flow;
        uncode(link.source); // Doesn't matter if done multiple times on each node.
      } else {
        nodeFlow[link.source] += link.flow;
        uncode(link.target); // Doesn't matter if done multiple times on each node.
      }
      // TODO: Should flow double before moving to nodes, does it cancel out in normalization?

      // Markov time 2 on the full network will correspond to markov time 1 between the real nodes.
      link.flow *= 2;
    }
    // TODO: Should flow double before moving to nodes, does it cancel out in normalization?

    // The teleportation that landed on the feature nodes lands on the coded nodes instead.
    // Otherwise the weights sum to less than 1, part of the recorded teleportation leaves
    // every module and enters none, and module enter and exit flow do not balance.
    normalize(nodeTeleportWeights);

    return true;
  }

  if (config.bipartiteTeleportation) {
    for (auto& link : flowLinks) {
      // Markov time 2 on the full network will correspond to markov time 1 between the real nodes.
      link.flow *= 2;
    }
  }
  return false;
}

} // namespace infomap
