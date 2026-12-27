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
#include <iterator>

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

} // namespace

void FlowCalculator::calcDirectedRelaxToSelfFlow(const StateNetwork& network, const Config& config) noexcept
{
  // Node flow for --multilayer-relax-to-self. This mirrors calcDirectedFlow but
  // uses a two-step transition: an intra-layer link is an ordinary one-hop, while
  // an inter-layer link (to the same physical node in another layer) is transient
  // -- its flow is relayed through the target's intra-layer out-links (the deferred
  // relax intra-step) within the same iteration, so the inter-layer target accrues
  // no visit. The fused inter+intra step equals the default spread model's
  // transition, so the stationary node flow is exactly spread's on the compact
  // O(L*k) network -- the same two-step trick as calcDirectedBipartiteFlow. The
  // matching link flow is produced in relayInterLayerFlow().
  m_flowMethod = "directed multilayer relax-to-self (two-step)";
  describeTeleportation(config);

  std::vector<char> isInterLayer(flowLinks.size(), 0);
  {
    const auto physId = physicalIds(network);
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      isInterLayer[k] = connectsLayers(flowLinks[k], physId);
    }
  }

  // Calculate the teleport rate distribution
  if (config.teleportToNodes) {
    teleportToNodeWeights(network);
  } else if (!config.recordedTeleportation) {
    // Teleport proportionally to out-degree. A node has the same out-weight here as
    // in the spread network.
    for (const auto& link : flowLinks) {
      nodeTeleportWeights[link.source] += link.flow;
    }
    normalize(nodeTeleportWeights);
  } else {
    // Teleport proportionally to in-degree in the spread network, where the weight of
    // an inter-layer link lands on the target's intra-layer out-neighbours instead of
    // on the target itself.
    std::vector<double> intraOutWeight(numNodes, 0.0);
    std::vector<double> interInWeight(numNodes, 0.0);
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (isInterLayer[k]) {
        interInWeight[link.target] += link.flow;
      } else {
        intraOutWeight[link.source] += link.flow;
        nodeTeleportWeights[link.target] += link.flow;
      }
    }
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (!isInterLayer[k] && intraOutWeight[link.source] > 0.0) {
        nodeTeleportWeights[link.target] += interInWeight[link.source] * link.flow / intraOutWeight[link.source];
      }
    }
    normalize(nodeTeleportWeights);
  }

  // Normalize link weights with respect to its source nodes total out-link weight;
  ListedLinks { flowLinks }.divideBySource(sumLinkOutWeight);

  // Accumulate per-node intra-layer out-mass.
  std::vector<double> intraOutSum(numNodes, 0.0);
  for (unsigned int k = 0; k < flowLinks.size(); ++k) {
    if (!isInterLayer[k]) {
      intraOutSum[flowLinks[k].source] += flowLinks[k].flow;
    }
  }

  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  std::vector<double> interArrived(numNodes, 0.0);
  double danglingRank = 0.0;

  // One fused transition step. First pass: every intra-layer link makes the ordinary
  // one-hop dst += beta * P(src->dst) * src[src], while flow arriving on an inter-layer
  // link is held back in interArrived (its target is not visited). Second pass: push
  // that held-back flow on through the target's intra-layer out-links, split by their
  // transition probability -- the deferred relax intra-step.
  const auto twoStep = [&](const double beta, const std::vector<double>& src, std::vector<double>& dst) {
    std::fill(interArrived.begin(), interArrived.end(), 0.0);
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (isInterLayer[k]) {
        interArrived[link.target] += beta * link.flow * src[link.source];
      } else {
        dst[link.target] += beta * link.flow * src[link.source];
      }
    }
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (!isInterLayer[k] && intraOutSum[link.source] > 0.0) {
        dst[link.target] += interArrived[link.source] * link.flow / intraOutSum[link.source];
      }
    }
  };

  const auto iteration = [&](unsigned int iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowTmp[i] = teleportationFlow * nodeTeleportWeights[i];
    }
    twoStep(beta, nodeFlow, nodeFlowTmp);
    return advanceFlow(nodeFlowTmp, numNodes, iter, "flow");
  };

  const auto result = iterateTeleportingFlow(config, nodeFlow, config.teleportationProbability, iteration);
  recordIteration(result);

  double sumNodeRank = 1.0;
  double beta = 1.0 - config.teleportationProbability;

  if (!config.recordedTeleportation) {
    // Take one last (un-teleported) two-step iteration and normalize node flow.
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);
    twoStep(1.0, nodeFlowTmp, nodeFlow);
    if (sumNodeRank > 0.0) {
      normalize(nodeFlow, sumNodeRank);
    }
    beta = 1.0;
  }

  // Update the links with their global flow from the PageRank values.
  // (Inter-layer links get their transit flow here; relayInterLayerFlow() also puts it on
  // the target's intra-layer links for the matching two-step link flow.)
  for (auto& link : flowLinks) {
    link.flow *= beta * nodeFlowTmp[link.source] / sumNodeRank;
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

  const auto bipartiteStartId = network.bipartiteStartId();
  const auto firstFeatureLink = std::next(begin(flowLinks), bipartiteLinkStartIndex);

  if (config.teleportToNodes) {
    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
      if (node.id < bipartiteStartId) {
        nodeTeleportWeights[nodeIndex] = node.weight;
      }
    });
  } else {
    // Teleport proportionally to out-degree, or in-degree if recorded teleportation.
    // Two-step degree: sum of products between incoming and outgoing links from bipartite nodes

    if (config.recordedTeleportation) {
      for (auto link = firstFeatureLink; link != end(flowLinks); ++link) {
        // target is an ordinary node
        nodeTeleportWeights[link->target] += link->flow;
      }
    } else {
      // Unrecorded teleportation

      for (auto link = begin(flowLinks); link != firstFeatureLink; ++link) {
        // source is an ordinary node
        nodeTeleportWeights[link->source] += link->flow;
      }
    }
  }

  normalize(nodeTeleportWeights);

  nodeFlow = nodeTeleportWeights;

  // Normalize link weights with respect to its source nodes total out-link weight;
  ListedLinks { flowLinks }.divideBySource(sumLinkOutWeight);

  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  double danglingRank = 0.0;

  // Calculate two-step PageRank
  const auto iteration = [&](unsigned int iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();

    // Flow from teleportation
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < bipartiteStartIndex; ++i) {
      nodeFlowTmp[i] = teleportationFlow * nodeTeleportWeights[i];
    }

    for (unsigned int i = bipartiteStartIndex; i < numNodes; ++i) {
      nodeFlowTmp[i] = 0.0;
    }

    // Flow from links
    // First step
    for (auto link = begin(flowLinks); link != firstFeatureLink; ++link) {
      nodeFlow[link->target] += beta * link->flow * nodeFlow[link->source];
    }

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
      nodeFlowTmp[i] += danglingFeatureFlow * nodeTeleportWeights[i];
    }

    // Second step back to primary nodes
    for (auto link = firstFeatureLink; link != end(flowLinks); ++link) {
      nodeFlowTmp[link->target] += link->flow * nodeFlow[link->source];
    }

    return advanceFlow(nodeFlowTmp, bipartiteStartIndex, iter, "ranks");
  };

  const auto result = iterateTeleportingFlow(config, nodeFlow, config.teleportationProbability, iteration);
  recordIteration(result);

  double sumNodeRank = 1.0;
  const double beta = config.recordedTeleportation ? 1.0 - config.teleportationProbability : 1.0;

  // The feature flow of the final primary flow. The power iteration resets it to 0 at the
  // end of each iteration, and the feature -> primary links need it below.
  for (auto link = begin(flowLinks); link != firstFeatureLink; ++link) {
    nodeFlowTmp[link->target] += beta * link->flow * nodeFlowTmp[link->source];
  }

  if (!config.recordedTeleportation) {
    // Take one last power iteration excluding the teleportation and normalize node flow
    // to sum 1.0. The flow that stops at a dangling node never reaches the primary side,
    // so the sum is less than 1 when there is one.
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);

    // Second step back to primary nodes
    for (auto link = firstFeatureLink; link != end(flowLinks); ++link) {
      nodeFlow[link->target] += link->flow * nodeFlowTmp[link->source];
    }
    normalize(nodeFlow);
  }

  // Update the links with their global flow from the PageRank values. The feature flow
  // already includes beta, which is 1 if unrecorded teleportation.
  for (auto link = begin(flowLinks); link != end(flowLinks); ++link) {
    const auto isPrimarySide = link < firstFeatureLink;
    link->flow *= (isPrimarySide ? beta : 1.0) * nodeFlowTmp[link->source] / sumNodeRank;
  }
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
