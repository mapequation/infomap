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
#include <cmath>
#include <limits>

namespace infomap {

using detail::iterateToStationaryFlow;
using detail::ListedLinks;
using detail::StepsByTarget;

namespace {

  // The strength of the prior between two nodes, relative to the mean link weight
  double priorRate(const StateNetwork& network, const Config& config)
  {
    const unsigned int N = network.numNodes();
    const unsigned int Np = network.numPhysicalNodes();
    if (Np < N) {
      // Adjust for higher-order network, lnN/N^2 recovers lnN/N on physical network, but divide by N again because physically unconstrained teleportation
      return config.regularizationStrength * std::log(Np) / (static_cast<double>(Np) * Np * Np);
    }
    const unsigned int numTeleportationTargets = config.noSelfLinks ? N - 1 : N;
    return config.regularizationStrength * std::log(N) / numTeleportationTargets;
  }

} // namespace

void FlowCalculator::setUniformFlow()
{
  const auto uniformFlow = 1.0 / numNodes;
  nodeFlow.assign(numNodes, uniformFlow);
  nodeTeleportWeights.assign(numNodes, uniformFlow);
  nodeTeleportFlow.assign(numNodes, uniformFlow);
}

void FlowCalculator::calcDirectedRegularizedFlow(const StateNetwork& network, const Config& config) noexcept
{
  m_flowMethod = "directed regularized flow";
  m_teleportation = "recorded, Bayesian prior to nodes";

  // Calculate node weights w_i = s_i/k_i, where s_i is the node strength (weighted degree) and k_i the (unweighted) degree
  unsigned int N = network.numNodes();

  std::vector<unsigned int> k_out(N, 0);
  std::vector<unsigned int> k_in(N, 0);
  std::vector<double> s_out(N, 0);
  std::vector<double> s_in(N, 0);
  // Average link weight sum(s_in + s_out) / sum(k_in + k_out) (Eq. 13 in Smiljanić et al. 2021).
  // Every link is one out-link and one in-link, a self-link too, as in u_out and u_in below,
  // so this is sumLinkWeight / numLinks, not the undirected sumWeightedDegree / sumDegree.
  double sum_s = sumLinkWeight;
  unsigned int sum_k = network.numLinks();
  if (sum_k == 0) {
    setUniformFlow();
    return;
  }
  double average_weight = sum_s / sum_k;

  for (auto& link : flowLinks) {
    k_out[link.source] += 1;
    s_out[link.source] += link.flow;
    k_in[link.target] += 1;
    s_in[link.target] += link.flow;
  }

  double min_u_out = std::numeric_limits<double>::max();
  double min_u_in = std::numeric_limits<double>::max();
  for (unsigned int i = 0; i < N; ++i) {
    if (k_out[i] > 0) {
      min_u_out = std::min(min_u_out, s_out[i] / k_out[i]);
    }
    if (k_in[i] > 0) {
      min_u_in = std::min(min_u_in, s_in[i] / k_in[i]);
    }
  }

  auto u_out = [&s_out, &k_out, min_u_out](auto i) { return k_out[i] == 0 ? min_u_out : s_out[i] / k_out[i]; };
  auto u_in = [&s_in, &k_in, min_u_in](auto i) { return k_in[i] == 0 ? min_u_in : s_in[i] / k_in[i]; };

  const double lambda = priorRate(network, config);
  double u_t = average_weight;

  double sum_u_in = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    sum_u_in += u_in(i);
  }

  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportWeights[i] = u_in(i) / sum_u_in;
  }

  // What a node spreads over the prior, to the other nodes only without self-links
  const auto t_out = [&](unsigned int i) { return lambda / u_t * u_out(i) * (config.noSelfLinks ? sum_u_in - u_in(i) : sum_u_in); };

  std::vector<double> alpha(N, 0);
  for (unsigned int i = 0; i < N; ++i) {
    auto t_i = t_out(i);
    // = 1 for dangling nodes, also at strength 0 where t_i = 0 would make it 0/0
    alpha[i] = s_out[i] > 0 ? t_i / (s_out[i] + t_i) : 1.0;
    if (config.noSelfLinks) {
      // Inflate to adjust for no self-teleportation. Teleporting at alpha / (1 - w_i) to every
      // node, the node itself included, sends alpha w_j / (1 - w_i) to each other node j: what
      // teleporting at alpha to the others only sends. The self part is no step of the walk:
      // the node follows its links at 1 - alpha (the beta below), and since a node always
      // shares its module with itself, the map equation never charges it. This keeps each
      // teleportation flow a source term times a target weight, which the map equation sums
      // over modules.
      alpha[i] /= 1 - nodeTeleportWeights[i];
    }
  }

  // Normalize link weights with respect to its source nodes total out-link weight;
  ListedLinks { flowLinks }.divideBySource(sumLinkOutWeight);

  const StepsByTarget steps(flowLinks, numNodes);
  std::vector<double> linkRate(numNodes);
  for (unsigned int i = 0; i < numNodes; ++i) {
    linkRate[i] = 1 - alpha[i] * (config.noSelfLinks ? 1 - nodeTeleportWeights[i] : 1);
  }

  std::vector<double> nodeFlowTmp(numNodes, 0.0);

  // Calculate PageRank
  const auto iteration = [&](unsigned int iter) {
    double teleTmp = 0.0;
    for (unsigned int i = 0; i < N; ++i) {
      teleTmp += alpha[i] * nodeFlow[i];
    }

    for (unsigned int i = 0; i < N; ++i) {
      nodeFlowTmp[i] = nodeTeleportWeights[i] * (config.noSelfLinks ? (teleTmp - alpha[i] * nodeFlow[i]) : teleTmp);
    }

    // Flow from links
    steps.addStep(nodeFlowTmp, [&](double& sum, unsigned int source, double probability) {
      const double flow = linkRate[source] * probability * nodeFlow[source];
      sum += flow;
    });

    return advanceFlow(nodeFlowTmp, numNodes, iter, "ranks");
  };

  const auto result = iterateToStationaryFlow(config, nodeFlow, iteration);
  recordIteration(result);

  for (auto& link : flowLinks) {
    link.flow *= linkRate[link.source] * nodeFlow[link.source];
  }

  nodeTeleportFlow.assign(numNodes, 0.0);
  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportFlow[i] = nodeFlow[i] * alpha[i];
  }
}

void FlowCalculator::calcUndirectedRegularizedFlow(const StateNetwork& network, const Config& config) noexcept
{
  m_flowMethod = "undirected regularized flow";
  m_teleportation = "recorded, Bayesian prior to nodes";

  // Calculate node weights w_i = s_i/k_i, where s_i is the node strength (weighted degree) and k_i the (unweighted) degree
  unsigned int N = network.numNodes();
  std::vector<unsigned int> k(N, 0);
  std::vector<double> s(N, 0);
  double sum_s = sumWeightedDegree;
  // An undirected run reads a link a b and its opposite link b a as one link
  unsigned int sum_k = network.sumDegree();
  if (sum_k == 0) {
    setUniformFlow();
    return;
  }
  double average_weight = sum_s / sum_k;

  // Undirected flow keeps the network's node order, so these are its CSR indices
  for (auto& link : flowLinks) {
    k[link.source] += 1;
    s[link.source] += link.flow;
    if (link.source != link.target) {
      k[link.target] += 1;
      s[link.target] += link.flow;
    }
  }

  double min_u = std::numeric_limits<double>::max();
  for (unsigned int i = 0; i < N; ++i) {
    if (k[i] > 0) {
      min_u = std::min(min_u, s[i] / k[i]);
    }
  }

  auto u = [&s, &k, min_u](auto i) { return k[i] == 0 ? min_u : s[i] / k[i]; };

  const double lambda = priorRate(network, config);
  double u_t = average_weight;

  double sum_u = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    sum_u += u(i);
  }

  // nodeTeleportWeights is the fraction of teleportation flow landing on each node. This is proportional to u_in
  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportWeights[i] = u(i) / sum_u;
  }

  // What a node spreads over the prior, to the other nodes only without self-links
  const auto t = [&](unsigned int i) { return lambda / u_t * u(i) * (config.noSelfLinks ? sum_u - u(i) : sum_u); };

  std::vector<double> alpha(N, 0);
  double sum_t = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    auto t_i = t(i);
    // = 1 for isolated nodes, also at strength 0 where t_i = 0 would make it 0/0
    alpha[i] = s[i] > 0 ? t_i / (s[i] + t_i) : 1.0;
    if (config.noSelfLinks) {
      // Inflate to adjust for no self-teleportation, as in calcDirectedRegularizedFlow
      alpha[i] /= 1 - nodeTeleportWeights[i];
    }
    sum_t += t_i;
  }

  ListedLinks { flowLinks }.divideBySource(sumLinkOutWeight);

  for (unsigned int i = 0; i < N; ++i) {
    nodeFlow[i] = (s[i] + t(i)) / (sum_s + sum_t);
  }

  nodeTeleportFlow.assign(numNodes, 0.0);
  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportFlow[i] = nodeFlow[i] * alpha[i];
  }

  for (auto& link : flowLinks) {
    // 1 - alpha before the inflation above
    double beta = 1 - alpha[link.source] * (config.noSelfLinks ? 1 - nodeTeleportWeights[link.source] : 1);
    // Both directions of an undirected link, but a self-link has only one, as in
    // calcUndirectedFlow.
    const double numDirections = link.source != link.target ? 2 : 1;
    link.flow *= beta * nodeFlow[link.source] * numDirections;
  }
}

} // namespace infomap
