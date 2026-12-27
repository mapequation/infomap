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
#include "../config/Config.h"
#include <numeric>

namespace infomap {

using detail::FactoredLinks;
using detail::iterateTeleportingFlow;
using detail::ListedLinks;
using detail::normalize;

template <typename Links>
void FlowCalculator::calcDirectedFlow(const StateNetwork& network, const Config& config, Links links) noexcept
{
  m_flowMethod = "directed links";
  describeTeleportation(config);

  // Calculate the teleport rate distribution
  if (config.teleportToNodes) {
    teleportToNodeWeights(network);
  } else {
    // Teleport to links

    // Teleport proportionally to out-degree, or in-degree if recorded teleportation.
    // Normalized by their own sum, so the weights sum to 1 to rounding. The power
    // iteration rescales the flow whenever its total drifts from 1, and weights that
    // sum to 1 - 1e-10 make it cycle there instead of converging.
    links.addValues(nodeTeleportWeights, config.recordedTeleportation);
    normalize(nodeTeleportWeights);
  }

  // Normalize link weights with respect to its source nodes total out-link weight;
  links.divideBySource(sumLinkOutWeight);
  auto addStep = links.stepper(numNodes);

  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  double danglingRank = 0.0;

  // Calculate PageRank
  const auto iteration = [&](unsigned int iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();

    // Flow from teleportation
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowTmp[i] = teleportationFlow * nodeTeleportWeights[i];
    }

    // Flow from links
    addStep(nodeFlow, beta, nodeFlowTmp);

    return advanceFlow(nodeFlowTmp, numNodes, iter, "flow");
  };

  const auto result = iterateTeleportingFlow(config, nodeFlow, config.teleportationProbability, iteration);
  recordIteration(result);

  double sumNodeRank = 1.0;
  double beta = 1.0 - config.teleportationProbability;

  if (!config.recordedTeleportation) {
    // Take one last power iteration excluding the teleportation
    // and normalize node flow
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);

    links.addStepDividedBy(nodeFlowTmp, sumNodeRank, nodeFlow);

    beta = 1.0;
  }

  // Update the links with their global flow from the PageRank values.
  // Note: beta is set to 1 if unrecorded teleportation
  links.multiplyBySource(nodeFlowTmp, beta, sumNodeRank);
}

void FlowCalculator::calcDirectedFlow(const StateNetwork& network, const Config& config) noexcept
{
  calcDirectedFlow(network, config, ListedLinks { flowLinks });
}

void FlowCalculator::calcDirectedImplicitFlow(StateNetwork& network, const Config& config)
{
  auto& links = network.implicitLinksToScale();

  // No link list needs the dangling nodes first here, so the nodes keep the network's order
  nodeIndices.resize(numNodes);
  std::iota(begin(nodeIndices), end(nodeIndices), 0);

  // The two values of each state node start as its scales, which give the weights of its
  // links, and end as its flow scales
  links.intraFlowScale = links.intraScale;
  links.relaxFlowScale = links.relaxScale;
  const FactoredLinks factoredLinks { links, links.intraFlowScale, links.relaxFlowScale };

  // The link-weight totals are summed from the links, per source node first, as for links
  // listed one by one. The flow starts from each node's share of the weighted degree,
  // with a self-link counted once.
  double sumSelfLinkWeight = 0.0;
  factoredLinks.addValues(nodeFlow, true);
  for (unsigned int s = 0; s < numNodes; ++s) {
    nodeOutDegree[s] = links.outDegree(s);
    if (nodeOutDegree[s] == 0) {
      danglingIndices.push_back(s);
    }
    sumLinkOutWeight[s] = links.outWeight(s);
    const double selfLinkWeight = links.selfLinkWeight(s);
    sumSelfLinkWeight += selfLinkWeight;
    nodeFlow[s] += sumLinkOutWeight[s] - selfLinkWeight;
  }
  sumLinkWeight = std::accumulate(cbegin(sumLinkOutWeight), cend(sumLinkOutWeight), 0.0);
  sumWeightedDegree = 2 * sumLinkWeight - sumSelfLinkWeight;
  normalize(nodeFlow, sumWeightedDegree);

  calcDirectedFlow(network, config, factoredLinks);

  // What each node sends and receives along its links, which finalize() has no list of
  implicitLinkExitFlow.assign(numNodes, 0.0);
  implicitLinkEnterFlow.assign(numNodes, 0.0);
  for (unsigned int s = 0; s < numNodes; ++s) {
    implicitLinkExitFlow[s] = links.outFlow(s);
  }
  factoredLinks.addValues(implicitLinkEnterFlow, true);
}

} // namespace infomap
