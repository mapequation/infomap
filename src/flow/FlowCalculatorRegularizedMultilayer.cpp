/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCalculator.h"
#include "../network/StateNetwork.h"
#include "../io/Config.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <unordered_map>

namespace infomap {

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
using detail::iterateToStationaryFlow;

void FlowCalculator::calcDirectedRegularizedMultilayerFlow(const StateNetwork& network, const Config& config)
{
  // Calculate node weights w_i = s_i/k_i, where s_i is the node strength (weighted degree) and k_i the (unweighted) degree
  unsigned int N = network.numNodes();
  unsigned int N_phys = network.numPhysicalNodes();
  unsigned int L = network.numLayers();

  std::unordered_map<unsigned int, unsigned int> layerIdToIndex;
  unsigned int layerIndex = 0;
  for (unsigned int layerId : network.layers()) {
    layerIdToIndex[layerId] = layerIndex++;
  }

  std::vector<bool> isInterLink(flowLinks.size(), false);
  std::vector<unsigned int> layerIndices(N);

  // The prior a state node carries depends on the shape of the state network around it:
  // how many nodes its own layer holds (its prior targets) and how many layers hold its
  // physical node. Both are read off the network rather than assumed, so this covers a
  // state network built with --multilayer-skip-absent-nodes as well as the default full
  // one, where they are N_phys and L for every node.
  std::vector<unsigned int> numNodesInLayer(L, 0);
  std::unordered_map<unsigned int, unsigned int> numLayersOfPhysNode;

  forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
    layerIndices[nodeIndex] = layerIdToIndex[node.layerId];
    ++numNodesInLayer[layerIndices[nodeIndex]];
    ++numLayersOfPhysNode[node.physicalId];
  });

  const auto physId = physicalIds(network);
  unsigned int linkIndex = 0;
  for (const auto& link : flowLinks) {
    isInterLink[linkIndex++] = physId[link.source] == physId[link.target];
  }

  std::vector<unsigned int> k_out(N, 0);
  std::vector<unsigned int> k_in(N, 0);
  std::vector<double> s_out(N, 0);
  std::vector<double> s_in(N, 0);
  std::vector<double> inter_out(N, 0);

  linkIndex = 0;
  for (auto& link : flowLinks) {
    if (isInterLink[linkIndex++]) {
      inter_out[link.source] += link.flow;
    } else {
      k_out[link.source] += 1;
      s_out[link.source] += link.flow;
      k_in[link.target] += 1;
      s_in[link.target] += link.flow;
    }
  }

  // The intra-layer prior uses the continuous configuration model of the single-layer
  // regularized flow: the prior weight from state node i to state node j in the same
  // layer is c_ij = (sum_kappa / sum_sigma) * u_out(i) * u_in(j), where u is a node's
  // mean link weight per distinct neighbour. Every quantity is measured inside the
  // layer, over the nodes that layer holds, so a layer's own weight scale sets its prior.
  std::vector<double> u_out(N, 0.0);
  std::vector<double> u_in(N, 0.0);
  std::vector<double> minUOut(L, std::numeric_limits<double>::max());
  std::vector<double> minUIn(L, std::numeric_limits<double>::max());

  for (unsigned int i = 0; i < N; ++i) {
    const auto layer = layerIndices[i];
    if (k_out[i] > 0) {
      minUOut[layer] = std::min(minUOut[layer], s_out[i] / k_out[i]);
    }
    if (k_in[i] > 0) {
      minUIn[layer] = std::min(minUIn[layer], s_in[i] / k_in[i]);
    }
  }

  for (unsigned int a = 0; a < L; ++a) {
    // A layer with no intra links has no weight scale of its own to borrow from.
    if (minUOut[a] == std::numeric_limits<double>::max()) {
      minUOut[a] = 1.0;
    }
    if (minUIn[a] == std::numeric_limits<double>::max()) {
      minUIn[a] = 1.0;
    }
  }

  std::vector<double> sumUIn(L, 0.0);
  std::vector<double> sumDegree(L, 0.0);
  std::vector<double> sumStrength(L, 0.0);
  std::vector<double> sumSOut(L, 0.0);

  for (unsigned int i = 0; i < N; ++i) {
    const auto layer = layerIndices[i];
    u_out[i] = k_out[i] == 0 ? minUOut[layer] : s_out[i] / k_out[i];
    u_in[i] = k_in[i] == 0 ? minUIn[layer] : s_in[i] / k_in[i];
    sumUIn[layer] += u_in[i];
    sumDegree[layer] += k_in[i] + k_out[i];
    sumStrength[layer] += s_in[i] + s_out[i];
    sumSOut[layer] += s_out[i];
  }

  // A zero intra-layer prior is not a weak prior: there is nothing to regularize inside a
  // layer, so the intra-layer step falls back to the unregularized flow model. There,
  // teleportation is left to nodes with no out-link to follow, it goes to links rather
  // than uniformly over nodes, and it is not recorded in the codelength.
  const bool intraPriorIsZero = config.regularizationStrength * config.intraRegularizationStrength == 0.0;

  // What a state node spreads over its layer is lambda_intra times the sum of the c_ij
  // above, with lambda_intra = ln(N)/(L_i N): the per-target rate that keeps the
  // connectivity the prior induces between physical nodes at the ln(N)/N threshold. A
  // node in fewer layers gets a higher rate per layer, because the pair has fewer layers
  // in which to meet.
  //
  // --intra-regularization-strength 0 drops this term, so a state node with observed
  // out-links follows them alone. One without any still has to pass on the flow that
  // reaches it from its own counterparts in other layers, so alpha stays 1 there.
  std::vector<double> intraOutWeight(N, 0.0);
  std::vector<bool> avoidSelfTeleportation(N, false);

  for (unsigned int i = 0; i < N; ++i) {
    const auto layer = layerIndices[i];
    const auto numLayersForNode = numLayersOfPhysNode[physId[i]];
    const double lambdaIntra = config.regularizationStrength * config.intraRegularizationStrength * std::log(N_phys) / (static_cast<double>(numLayersForNode) * N_phys);
    // sum_kappa / sum_sigma is the inverse mean link weight of the layer.
    const double invMeanWeight = sumStrength[layer] > 0 ? sumDegree[layer] / sumStrength[layer] : 1.0;
    const double sumTargets = config.noSelfLinks ? sumUIn[layer] - u_in[i] : sumUIn[layer];

    intraOutWeight[i] = lambdaIntra * invMeanWeight * u_out[i] * sumTargets;
    if (intraPriorIsZero) {
      nodeTeleportWeights[i] = sumSOut[layer] > 0 ? s_out[i] / sumSOut[layer] : 1.0 / numNodesInLayer[layer];
    } else {
      nodeTeleportWeights[i] = sumUIn[layer] > 0 ? u_in[i] / sumUIn[layer] : 1.0 / numNodesInLayer[layer];
    }
    // A node that is its layer's only teleport target has nowhere else to go, so the
    // correction for forbidden self-teleportation cannot apply to it: it would divide by
    // zero here and then cancel the layer's whole teleport flow.
    avoidSelfTeleportation[i] = config.noSelfLinks && nodeTeleportWeights[i] < 1.0;
  }

  auto intraLayerTeleRate = [&s_out, &k_out, &intraOutWeight](auto i) { return k_out[i] == 0 ? 1 : intraOutWeight[i] / (intraOutWeight[i] + s_out[i]); };

  std::vector<double> alpha(N, 0);
  std::vector<double> alphaInter(N, 0);
  for (unsigned int i = 0; i < N; ++i) {
    alpha[i] = intraLayerTeleRate(i); // = 1 for dangling nodes
    double intraOutTotal = s_out[i] + intraOutWeight[i];
    if (intraPriorIsZero && k_out[i] == 0) {
      // Nothing observed here and no prior to stand in for it, so the unrecorded
      // teleportation takes the place of the missing out-links and has to carry their
      // weight against the inter-layer step: the flow a typical node of the layer sends
      // out. Without this the vertical step would take all of the node's flow simply
      // because nothing was observed at it, which is the sparsity artifact the
      // regularization exists to remove, and the relax-rate model does not have it
      // either -- there the split between layers is set by r, not by what was observed.
      intraOutTotal = numNodesInLayer[layerIndices[i]] > 0
          ? sumSOut[layerIndices[i]] / numNodesInLayer[layerIndices[i]]
          : 0.0;
    }
    const double sumOutWeight = inter_out[i] + intraOutTotal;
    // A node with no prior, no observed links and no inter-layer coupling has nothing to
    // divide by. It takes a prior turned off through --regularization-strength 0 or both
    // of its two parts, leaving an isolated node with no flow to distribute.
    alphaInter[i] = sumOutWeight == 0 ? 0 : inter_out[i] / sumOutWeight;
    if (avoidSelfTeleportation[i]) {
      // Inflate to adjust for no self-teleportation, as in calcDirectedRegularizedFlow.
      // The node then follows its links at intraLinkRate below, not at 1 - alpha.
      alpha[i] /= 1 - nodeTeleportWeights[i];
    }
  }

  // The share of the intra-step flow that follows the intra-layer links: 1 - alpha before the
  // inflation above. The power iteration and the link flows written after it both use it.
  auto intraLinkRate = [this, &alpha, &avoidSelfTeleportation](unsigned int i) {
    return 1 - alpha[i] * (avoidSelfTeleportation[i] ? 1 - nodeTeleportWeights[i] : 1);
  };

  // Normalize link weights to probabilities, separate for intra and inter links
  linkIndex = 0;
  for (auto& link : flowLinks) {
    if (isInterLink[linkIndex++]) {
      link.flow /= inter_out[link.source];
    } else {
      if (k_out[link.source] > 0) {
        link.flow /= s_out[link.source];
      }
    }
  }

  std::vector<double> unrecordedInterFlow(N, 0);
  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  std::vector<double> layerTeleFlow(L, 0.0);

  for (unsigned int i = 0; i < N; ++i) {
    nodeFlow[i] = 1.0 / N;
  }

  // Calculate two-step PageRank:
  const auto iteration = [&](unsigned int iter) {
    // 1. Unrecorded inter-layer step: push fraction of flow on inter-layer links to temporary location
    linkIndex = 0;
    unrecordedInterFlow.assign(N, 0.0);
    for (auto& link : flowLinks) {
      if (!isInterLink[linkIndex++]) {
        continue;
      }
      unrecordedInterFlow[link.target] += alphaInter[link.source] * nodeFlow[link.source] * link.flow;
    }

    // 2. Recorded intra-layer step: push rest of flow plus temporarily stored flow to intra-layer with intra-layer teleportation
    layerTeleFlow.assign(L, 0.0);
    for (unsigned int i = 0; i < N; ++i) {
      layerTeleFlow[layerIndices[i]] += alpha[i] * ((1 - alphaInter[i]) * nodeFlow[i] + unrecordedInterFlow[i]);
    }

    for (unsigned int i = 0; i < N; ++i) {
      // Without self-teleportation a node receives the teleportation of the other nodes in its
      // layer: the layer's total less its own, which it sends from its intra-step flow.
      const double selfTeleFlow = avoidSelfTeleportation[i] ? alpha[i] * ((1 - alphaInter[i]) * nodeFlow[i] + unrecordedInterFlow[i]) : 0;
      nodeFlowTmp[i] = nodeTeleportWeights[i] * (layerTeleFlow[layerIndices[i]] - selfTeleFlow);
    }

    // Flow from links
    linkIndex = 0;
    for (const auto& link : flowLinks) {
      if (isInterLink[linkIndex++]) {
        continue;
      }
      nodeFlowTmp[link.target] += intraLinkRate(link.source) * link.flow * ((1 - alphaInter[link.source]) * nodeFlow[link.source] + unrecordedInterFlow[link.source]);
    }

    return advanceFlow(nodeFlowTmp, numNodes, iter, "ranks", 1.0e-4);
  };

  const auto result = iterateToStationaryFlow(config, nodeFlow, iteration);
  recordIteration(result);

  sumTeleFlow = std::accumulate(cbegin(layerTeleFlow), cend(layerTeleFlow), sumTeleFlow);

  // What each state node passes on to the intra-layer step, once the unrecorded
  // inter-layer step has moved flow between its own counterparts in other layers.
  std::vector<double> intraStepFlow(N, 0.0);
  for (unsigned int i = 0; i < N; ++i) {
    intraStepFlow[i] = (1 - alphaInter[i]) * nodeFlow[i] + unrecordedInterFlow[i];
  }

  // Without an intra-layer prior, teleportation only passes on the flow of state nodes
  // that have no observed out-link in their layer, and it stays out of the codelength.
  // As in the unregularized flow model, take one last step without it and renormalize to
  // the flow that moves along observed links. With no such node this changes nothing:
  // every alpha is then zero, so no flow teleports and the normalization is one.
  double movingFlow = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    if (k_out[i] > 0) {
      movingFlow += intraStepFlow[i];
    }
  }
  const bool unrecordedIntraTeleportation = intraPriorIsZero && movingFlow > 0;
  const double intraStepNorm = unrecordedIntraTeleportation ? movingFlow : 1.0;

  linkIndex = 0;
  enterFlow.assign(numNodes, 0.0);
  exitFlow.assign(numNodes, 0.0);
  for (auto& link : flowLinks) {
    if (isInterLink[linkIndex++]) {
      link.flow = alphaInter[link.source] * nodeFlow[link.source] * link.flow;
    } else {
      link.flow = intraLinkRate(link.source) * link.flow * intraStepFlow[link.source] / intraStepNorm;
    }
    // Need to add enter/exit flow to eventually collapse
    exitFlow[link.source] += link.flow;
    enterFlow[link.target] += link.flow;
  }

  nodeTeleportFlow.assign(numNodes, 0.0);

  if (unrecordedIntraTeleportation) {
    // A visit is an intra-layer link step, so that is all the reported flow counts. The
    // inter-layer step is unrecorded by construction and teleportation is now too, which
    // leaves every teleport flow zero and nothing for the codelength to charge for.
    sumTeleFlow = 0.0;
    nodeFlow.assign(numNodes, 0.0);
    linkIndex = 0;
    for (const auto& link : flowLinks) {
      if (isInterLink[linkIndex++]) {
        continue;
      }
      nodeFlow[link.target] += link.flow;
    }
    return;
  }

  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportFlow[i] = alpha[i] * intraStepFlow[i];

    exitFlow[i] += nodeTeleportFlow[i] * (1 - nodeTeleportWeights[i]);
    enterFlow[i] += (layerTeleFlow[layerIndices[i]] - nodeTeleportFlow[i]) * nodeTeleportWeights[i];
  }
}

void FlowCalculator::calcUndirectedRegularizedMultilayerFlow(const StateNetwork&, const Config&)
{
  throw std::runtime_error("Undirected regularized multilayer flow is not implemented.");
}
#else
namespace {
  const char* const featureError = "Regularized multilayer flow requires building with FEATURES=regularized-multilayer.";
} // namespace

void FlowCalculator::calcDirectedRegularizedMultilayerFlow(const StateNetwork&, const Config&)
{
  throw std::runtime_error(featureError);
}

void FlowCalculator::calcUndirectedRegularizedMultilayerFlow(const StateNetwork&, const Config&)
{
  throw std::runtime_error(featureError);
}
#endif // INFOMAP_FEATURE_REGULARIZED_MULTILAYER

} // namespace infomap
