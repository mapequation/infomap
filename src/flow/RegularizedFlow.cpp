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
#include "../network/StateNetwork.h"
#include "../config/Config.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <utility>
#include <vector>

namespace infomap {
namespace flow {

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

    /**
     * The Bayesian prior of Smiljanić et al. (2021): a weak link from every node to every node, of
     * weight proportional to the mean weight of the links out of the one and into the other. To
     * follow a prior link is to teleport.
     */
    class LinkPrior {
    public:
      // strength is that of the prior between two nodes, relative to a link of weight 1
      LinkPrior(double strength, std::vector<double> meanOutWeight, std::vector<double> meanInWeight, bool noSelfLinks)
          : m_strength(strength), m_noSelfLinks(noSelfLinks), m_meanOutWeight(std::move(meanOutWeight)), m_meanInWeight(std::move(meanInWeight)), m_sumInWeight(std::accumulate(m_meanInWeight.cbegin(), m_meanInWeight.cend(), 0.0))
      {
      }

      // The share of the teleportation that lands on the node
      double targetWeight(unsigned int node) const { return m_meanInWeight[node] / m_sumInWeight; }

      // The weight of the prior links from the node, to the other nodes only without self-links
      double outWeight(unsigned int node) const
      {
        return m_strength * m_meanOutWeight[node] * (m_noSelfLinks ? m_sumInWeight - m_meanInWeight[node] : m_sumInWeight);
      }

      // The rate that the node teleports at, given the weight of its own links
      double teleportationRate(unsigned int node, double linkWeight) const
      {
        const double priorWeight = outWeight(node);
        // 1 for a node without links, also at strength 0 where the prior has no weight either
        const double rate = linkWeight > 0 ? priorWeight / (linkWeight + priorWeight) : 1.0;
        // Inflate to adjust for no self-teleportation. Teleporting at rate / (1 - w_i) to every
        // node, the node itself included, sends rate w_j / (1 - w_i) to each other node j: what
        // teleporting at the rate to the others only sends. The self part is no step of the walk:
        // the node follows its links at linkRate() below, and since a node always shares its module
        // with itself, the map equation never charges it. This keeps each teleportation flow a
        // source term times a target weight, which the map equation sums over modules.
        return m_noSelfLinks ? rate / (1 - targetWeight(node)) : rate;
      }

      // The rate that the node follows its own links at: 1 less the rate before it was inflated
      double linkRate(unsigned int node, double teleportationRate) const
      {
        const double target = targetWeight(node);
        return 1 - teleportationRate * (m_noSelfLinks ? 1 - target : 1);
      }

    private:
      double m_strength;
      bool m_noSelfLinks;
      std::vector<double> m_meanOutWeight;
      std::vector<double> m_meanInWeight;
      double m_sumInWeight;
    };

    void setUniformFlow(FlowWorkspace& data)
    {
      const auto uniformFlow = 1.0 / data.numNodes;
      data.nodeFlow.assign(data.numNodes, uniformFlow);
      data.nodeTeleportWeights.assign(data.numNodes, uniformFlow);
      data.nodeTeleportFlow.assign(data.numNodes, uniformFlow);
    }

  } // namespace

  void calcDirectedRegularizedFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config) noexcept
  {
    data.method = "directed regularized flow";
    data.teleportation = "recorded, Bayesian prior to nodes";
    if (network.numLinks() == 0) {
      setUniformFlow(data);
      return;
    }

    LinkWeightPerNode outLinks(data.numNodes);
    LinkWeightPerNode inLinks(data.numNodes);
    for (const auto& link : data.flowLinks) {
      outLinks.add(link.source, link.flow);
      inLinks.add(link.target, link.flow);
    }
    // Average link weight sum(s_in + s_out) / sum(k_in + k_out) (Eq. 13 in Smiljanić et al. 2021).
    // Every link is one out-link and one in-link, a self-link too, as in outLinks and inLinks,
    // so this is not the undirected data.sumWeightedDegree / sumDegree.
    const double averageWeight = data.sumLinkWeight / network.numLinks();
    const LinkPrior prior(priorRate(network, config) / averageWeight, outLinks.means(), inLinks.means(), config.noSelfLinks);

    std::vector<double> alpha(data.numNodes);
    std::vector<double> linkRate(data.numNodes);
    for (unsigned int i = 0; i < data.numNodes; ++i) {
      data.nodeTeleportWeights[i] = prior.targetWeight(i);
      alpha[i] = prior.teleportationRate(i, outLinks.weight[i]);
      linkRate[i] = prior.linkRate(i, alpha[i]);
    }

    ListedLinks { data.flowLinks }.divideBySource(data.sumLinkOutWeight);
    const StepsByTarget steps(data.flowLinks, data.numNodes);
    std::vector<double> nextFlow(data.numNodes, 0.0);
    const auto iteration = [&](unsigned int iter) {
      const double sumTeleportation = std::inner_product(alpha.begin(), alpha.end(), data.nodeFlow.begin(), 0.0);
      for (unsigned int i = 0; i < data.numNodes; ++i) {
        nextFlow[i] = data.nodeTeleportWeights[i] * (config.noSelfLinks ? (sumTeleportation - alpha[i] * data.nodeFlow[i]) : sumTeleportation);
      }
      steps.addStep(nextFlow, [&](double& sum, unsigned int source, double probability) {
        const double flow = linkRate[source] * probability * data.nodeFlow[source];
        sum += flow;
      });
      return data.advanceFlow(nextFlow, data.numNodes, iter, "ranks");
    };
    data.convergence = iterateToStationaryFlow(config, data.nodeFlow, iteration);

    for (auto& link : data.flowLinks) {
      link.flow *= linkRate[link.source] * data.nodeFlow[link.source];
    }
    data.nodeTeleportFlow.resize(data.numNodes);
    std::transform(data.nodeFlow.begin(), data.nodeFlow.end(), alpha.begin(), data.nodeTeleportFlow.begin(), std::multiplies<double>());
  }

  void calcUndirectedRegularizedFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config) noexcept
  {
    data.method = "undirected regularized flow";
    data.teleportation = "recorded, Bayesian prior to nodes";
    // An undirected run reads a link a b and its opposite link b a as one link
    const unsigned int sumDegree = network.sumDegree();
    if (sumDegree == 0) {
      setUniformFlow(data);
      return;
    }

    LinkWeightPerNode links(data.numNodes);
    for (const auto& link : data.flowLinks) {
      links.add(link.source, link.flow);
      if (link.source != link.target)
        links.add(link.target, link.flow);
    }
    const double averageWeight = data.sumWeightedDegree / sumDegree;
    const LinkPrior prior(priorRate(network, config) / averageWeight, links.means(), links.means(), config.noSelfLinks);

    double sumPriorWeight = 0.0;
    for (unsigned int i = 0; i < data.numNodes; ++i) {
      sumPriorWeight += prior.outWeight(i);
    }

    // The walk is stationary where each node has flow in proportion to the weight of its links,
    // those of the prior too
    ListedLinks { data.flowLinks }.divideBySource(data.sumLinkOutWeight);
    data.nodeTeleportFlow.assign(data.numNodes, 0.0);
    std::vector<double> linkRate(data.numNodes);
    for (unsigned int i = 0; i < data.numNodes; ++i) {
      const double alpha = prior.teleportationRate(i, links.weight[i]);
      linkRate[i] = prior.linkRate(i, alpha);
      data.nodeTeleportWeights[i] = prior.targetWeight(i);
      data.nodeFlow[i] = (links.weight[i] + prior.outWeight(i)) / (data.sumWeightedDegree + sumPriorWeight);
      data.nodeTeleportFlow[i] = data.nodeFlow[i] * alpha;
    }
    for (auto& link : data.flowLinks) {
      // Both directions of an undirected link, but a self-link has only one, as in
      // calcUndirectedFlow()
      const double numDirections = link.source != link.target ? 2 : 1;
      link.flow *= linkRate[link.source] * data.nodeFlow[link.source] * numDirections;
    }
  }

} // namespace flow
} // namespace infomap
