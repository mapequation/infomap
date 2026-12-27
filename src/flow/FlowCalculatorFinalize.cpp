/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCalculator.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../network/StateNetwork.h"
#include "../io/Config.h"

namespace infomap {

using detail::normalize;

void FlowCalculator::finalize(StateNetwork& network, const Config& config, bool normalizeNodeFlow) noexcept
{
  // Hand the power iteration's outcome to the network so it outlives this calculator.
  StateNetwork::FlowConvergence convergence;
  convergence.haveIteration = m_haveIteration;
  convergence.converged = m_iteration.converged;
  convergence.iterations = m_iteration.iterations;
  convergence.error = m_iteration.error;
  convergence.rate = m_iteration.rate;
  convergence.acceleratedIterations = m_iteration.acceleratedIterations;
  network.setFlowConvergence(convergence);

  if (network.isBipartite() && adjustBipartiteFlow(config)) {
    normalizeNodeFlow = true;
  }

  if (config.multilayerRelaxToSelf && config.isMultilayerNetwork() && !network.isBipartite()) {
    relayInterLayerFlow(network);
  }

  if (config.useNodeWeightsAsFlow) {
    addFlowNote("Using node weights as flow");

    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) { nodeFlow[nodeIndex] = node.weight; });

    normalizeNodeFlow = true;
  }

  if (normalizeNodeFlow) {
    normalize(nodeFlow);
  }

  const auto sums = writeFlow(network, config);

  // The regularized multilayer flow has these already
  if (enterFlow.empty()) {
    if (!config.isUndirectedClustering() && !config.usesRegularizedFlow()) {
      calcEnterExitFlow(network, config);
    } else if (config.usesRegularizedFlow() && !config.isMultilayerNetwork()) {
      calcRegularizedEnterExitFlow(network, config);
    }
  }

  // Save enter/exit flow on nodes
  if (!enterFlow.empty()) {
    network.updateNodeFlow([&](StateNetwork::StateNode& node, unsigned int index) {
      node.enterFlow = enterFlow[nodeIndices[index]];
      node.exitFlow = exitFlow[nodeIndices[index]];
    });
  }

  printSummary(config, sums);
}

FlowCalculator::FlowSums FlowCalculator::writeFlow(StateNetwork& network, const Config& config)
{
  FlowSums sums;
  unsigned int linkIndex = 0;
  auto featureLinkIndex = bipartiteLinkStartIndex;

  if (network.haveImplicitLinks()) {
    // The flow is on the network already, as the two flow scales of each node
    sums.link = network.sumLinkFlow();
  } else {
    const CsrLinks& links = network.links();
    for (unsigned int srcIdx = 0; srcIdx < network.numNodes(); ++srcIdx) {
      const bool isFeatureNode = network.isBipartite() && network.nodeId(srcIdx) >= network.bipartiteStartId();
      auto& flowIndex = isFeatureNode ? featureLinkIndex : linkIndex;
      for (unsigned int e = links.rowBegin(srcIdx); e < links.rowEnd(srcIdx); ++e) {
        const double flow = flowLinks[flowIndex++].flow;
        network.setLinkFlow(e, flow);
        sums.link += flow;
      }
    }
  }

  const bool teleportsWithinLayers = config.isMultilayerNetwork() && config.regularized;

  // Empty for links in factored form
  const CsrLinks& links = network.links();

  sumTeleFlow = 0.0;

  network.updateNodeFlow([&](StateNetwork::StateNode& node, unsigned int srcIdx) {
    const auto nodeIndex = nodeIndices[srcIdx];
    node.flow = nodeFlow[nodeIndex];
    node.teleportWeight = nodeTeleportWeights[nodeIndex];
    node.teleFlow = !nodeTeleportFlow.empty() ? nodeTeleportFlow[nodeIndex] : nodeFlow[nodeIndex] * (nodeOutDegree[nodeIndex] == 0 ? 1 : config.teleportationProbability);
    node.teleportsWithinLayer = teleportsWithinLayers;
    // What is teleported between the layers
    const double teleFlow = teleportsWithinLayers ? 0.0 : node.teleFlow;
    node.enterFlow = node.flow;
    node.exitFlow = node.flow;

    if (!config.noSelfLinks) {
      // Remove self-teleportation flow
      node.enterFlow -= teleFlow * node.teleportWeight;
      node.exitFlow -= teleFlow * node.teleportWeight;

      // Remove self-link flow
      unsigned int norm = config.isUndirectedFlow() ? 2 : 1;
      for (unsigned int e = links.rowBegin(srcIdx); e < links.rowEnd(srcIdx); ++e) {
        if (links.target(e) == srcIdx) { // self-link: target index == source index
          node.enterFlow -= links.flow(e) / norm;
          node.exitFlow -= links.flow(e) / norm;
          break;
        }
      }
    }

    sumTeleFlow += teleFlow;
    sums.node += node.flow;
  });

  return sums;
}

void FlowCalculator::calcEnterExitFlow(const StateNetwork& network, const Config& config)
{
  enterFlow.assign(numNodes, 0);
  exitFlow.assign(numNodes, 0);
  double alpha = config.teleportationProbability;
  double sumDanglingFlow = 0.0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (nodeOutDegree[i] == 0) {
      sumDanglingFlow += nodeFlow[i];
    }
  }
  const CsrLinks& links = network.links(); // empty for links in factored form
  unsigned int networkIndex = 0;
  for (const auto& nodeIt : network.nodes()) {
    const auto& node = nodeIt.second;
    const auto srcIdx = networkIndex++;
    const auto sourceIndex = nodeIndices[srcIdx];
    double danglingFlow = network.isDangling(srcIdx) ? node.flow : 0.0;
    if (config.recordsTeleportation()) {
      // Don't let self-teleportation add to the enter/exit flow (i.e. multiply with (1.0 - node.data.teleportWeight))
      exitFlow[sourceIndex] += alpha * node.flow * (1.0 - node.teleportWeight);
      enterFlow[sourceIndex] += (alpha * (1.0 - node.flow) + (1 - alpha) * (sumDanglingFlow - danglingFlow)) * node.teleportWeight;
    }
    for (unsigned int e = links.rowBegin(srcIdx); e < links.rowEnd(srcIdx); ++e) {
      const auto targetIndex = nodeIndices[links.target(e)];
      exitFlow[sourceIndex] += links.flow(e);
      enterFlow[targetIndex] += links.flow(e);
    }
    if (network.haveImplicitLinks()) {
      // Links in factored form are not in the arrays above
      exitFlow[sourceIndex] += implicitLinkExitFlow[srcIdx];
      enterFlow[sourceIndex] += implicitLinkEnterFlow[srcIdx];
    }
  }
}

void FlowCalculator::calcRegularizedEnterExitFlow(const StateNetwork& network, const Config& config)
{
  // The links plus the teleportation to and from other nodes, as
  // PartitionSearch::initEnterExitFlow() sets them on the leaves.
  enterFlow.assign(numNodes, 0);
  exitFlow.assign(numNodes, 0);
  const bool undirectedLinks = config.isUndirectedClustering();
  const CsrLinks& links = network.links();
  unsigned int networkIndex = 0;
  for (const auto& nodeIt : network.nodes()) {
    const auto& node = nodeIt.second;
    const auto srcIdx = networkIndex++;
    const auto sourceIndex = nodeIndices[srcIdx];
    exitFlow[sourceIndex] += node.teleFlow * (1.0 - node.teleportWeight);
    enterFlow[sourceIndex] += (sumTeleFlow - node.teleFlow) * node.teleportWeight;
    for (unsigned int e = links.rowBegin(srcIdx); e < links.rowEnd(srcIdx); ++e) {
      if (links.target(e) == srcIdx)
        continue;
      const auto targetIndex = nodeIndices[links.target(e)];
      const double flow = undirectedLinks ? links.flow(e) / 2 : links.flow(e);
      exitFlow[sourceIndex] += flow;
      enterFlow[targetIndex] += flow;
      if (undirectedLinks) {
        exitFlow[targetIndex] += flow;
        enterFlow[sourceIndex] += flow;
      }
    }
  }
}

void FlowCalculator::printSummary(const Config& config, const FlowSums& sums) const
{
  Console console;
  console.section("Flow");
  console.metric("Model", io::stringify(config.flowModel));
  console.metric("Method", m_flowMethod.empty() ? "standard" : m_flowMethod);
  if (!m_teleportation.empty())
    console.metric("Teleportation", m_teleportation);
  if (m_haveIteration) {
    console.metric(m_iteration.converged ? "PageRank" : "PageRank warning",
                   fmt::format(FMT_STRING("{} iterations, error {}"), m_iteration.iterations, io::toPrecision(m_iteration.error)));
  }
  for (const auto& note : m_flowNotes)
    console.status("Note", note);
  console.metric("Node flow sum", io::toPrecision(sums.node));
  console.metric("Link flow sum", io::toPrecision(sums.link));
}

} // namespace infomap
