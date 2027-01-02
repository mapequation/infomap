/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowIteration.h"
#include "FlowWorkspace.h"
#include "FlowModels.h"
#include "FlowLinks.h"
#include "LinkWeightPerNode.h"
#include "../network/StateNetwork.h"
#include "../config/Config.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numeric>
#include <utility>
#include <vector>

namespace infomap {
namespace flow {

  namespace {

    // The sides of a bipartite network, which every link goes between. All nodes are on the first side
    // of any other network, where a link can go between any two.
    class NodeSides {
    public:
      explicit NodeSides(const FlowWorkspace& data, bool isBipartite)
          : m_isBipartite(isBipartite), m_numNodes(data.numNodes), m_secondStart(isBipartite ? data.bipartiteStartIndex : data.numNodes) {}

      bool isBipartite() const { return m_isBipartite; }
      unsigned int of(unsigned int node) const { return node < m_secondStart ? 0 : 1; }
      // The side of the nodes that a node can have a link to
      unsigned int linkedFrom(unsigned int node) const { return m_isBipartite ? 1 - of(node) : 0; }
      unsigned int smallestSize() const { return m_isBipartite ? std::min(m_secondStart, m_numNodes - m_secondStart) : m_numNodes; }

      // The sum of the values of the nodes on each side
      std::array<double, 2> sums(const std::vector<double>& values) const
      {
        const auto secondStart = values.cbegin() + m_secondStart;
        return { std::accumulate(values.cbegin(), secondStart, 0.0), std::accumulate(secondStart, values.cend(), 0.0) };
      }

      std::array<double, 2> sumProducts(const std::vector<double>& a, const std::vector<double>& b) const
      {
        const auto secondStart = a.cbegin() + m_secondStart;
        return { std::inner_product(a.cbegin(), secondStart, b.cbegin(), 0.0), std::inner_product(secondStart, a.cend(), b.cbegin() + m_secondStart, 0.0) };
      }

    private:
      bool m_isBipartite;
      unsigned int m_numNodes;
      unsigned int m_secondStart;
    };

    // The strength of the prior between two nodes, relative to the mean link weight
    double priorRate(const StateNetwork& network, const NodeSides& sides, const Config& config)
    {
      const unsigned int N = network.numNodes();
      if (sides.isBipartite()) {
        // Eq. 11 in Smiljanić et al. (2021): the nodes on the larger side have the fewest nodes to
        // link to, and the network is connected once they have lnN links each
        return config.regularizationStrength * std::log(N) / sides.smallestSize();
      }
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
     * weight proportional to the mean weight of the links out of the one and into the other. In a
     * bipartite network it goes from every node to every node on the other side. To follow a prior
     * link is to teleport.
     */
    class LinkPrior {
    public:
      // strength is that of the prior between two nodes, relative to a link of weight 1
      LinkPrior(double strength, const NodeSides& sides, std::vector<double> meanOutWeight, std::vector<double> meanInWeight, bool noSelfLinks)
          : m_strength(strength), m_sides(sides), m_noSelfLinks(noSelfLinks && !sides.isBipartite()), m_meanOutWeight(std::move(meanOutWeight)), m_meanInWeight(std::move(meanInWeight)), m_sumInWeight(sides.sums(m_meanInWeight))
      {
      }

      unsigned int numNodes() const { return static_cast<unsigned int>(m_meanInWeight.size()); }

      const NodeSides& sides() const { return m_sides; }

      // The share of the teleportation to the side of the node that lands on the node
      double targetWeight(unsigned int node) const { return m_meanInWeight[node] / m_sumInWeight[m_sides.of(node)]; }

      // The weight of the prior links from the node, to the other nodes only without self-links
      double outWeight(unsigned int node) const
      {
        const double sumInWeight = m_sumInWeight[m_sides.linkedFrom(node)];
        return m_strength * m_meanOutWeight[node] * (m_noSelfLinks ? sumInWeight - m_meanInWeight[node] : sumInWeight);
      }

      // Whether there is no prior link from a node to itself, though it could have one
      bool leavesOutSelf() const { return m_noSelfLinks; }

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
      NodeSides m_sides;
      bool m_noSelfLinks;
      std::vector<double> m_meanOutWeight;
      std::vector<double> m_meanInWeight;
      std::array<double, 2> m_sumInWeight; // On each side
    };

    struct DirectedLinkWeights {
      LinkWeightPerNode out;
      LinkWeightPerNode in;
    };

    DirectedLinkWeights directedLinkWeights(const FlowWorkspace& data)
    {
      DirectedLinkWeights links { LinkWeightPerNode(data.numNodes), LinkWeightPerNode(data.numNodes) };
      for (const auto& link : data.flowLinks) {
        links.out.add(link.source, link.flow);
        links.in.add(link.target, link.flow);
      }
      return links;
    }

    LinkWeightPerNode undirectedLinkWeights(const FlowWorkspace& data)
    {
      LinkWeightPerNode links(data.numNodes);
      for (const auto& link : data.flowLinks) {
        links.add(link.source, link.flow);
        if (link.source != link.target)
          links.add(link.target, link.flow);
      }
      return links;
    }

    // Of each node, as LinkPrior has them
    struct StepRates {
      std::vector<double> teleportation;
      std::vector<double> links;
    };

    StepRates stepRates(const LinkPrior& prior, const std::vector<double>& linkWeight)
    {
      StepRates rates { std::vector<double>(prior.numNodes()), std::vector<double>(prior.numNodes()) };
      for (unsigned int i = 0; i < prior.numNodes(); ++i) {
        rates.teleportation[i] = prior.teleportationRate(i, linkWeight[i]);
        rates.links[i] = prior.linkRate(i, rates.teleportation[i]);
      }
      return rates;
    }

    void setTeleportWeights(FlowWorkspace& data, const LinkPrior& prior)
    {
      for (unsigned int i = 0; i < data.numNodes; ++i)
        data.nodeTeleportWeights[i] = prior.targetWeight(i);
    }

    // The links have the probability of a step along them
    //
    // On a bipartite network the walker changes side in each step. Every link has its weight in the
    // flow of both its ends, so half of the flow starts on each side, as the iteration needs to
    // converge.
    void walkToStationaryFlow(FlowWorkspace& data, const StepRates& rates, const LinkPrior& prior, const Config& config)
    {
      const NodeSides& sides = prior.sides();
      const auto& alpha = rates.teleportation;
      const auto& linkRate = rates.links;
      const StepsByTarget steps(data.flowLinks, data.numNodes);
      std::vector<double> nextFlow(data.numNodes, 0.0);
      const auto iteration = [&](unsigned int iter) {
        const std::array<double, 2> sumTeleportation = sides.sumProducts(alpha, data.nodeFlow);
        for (unsigned int i = 0; i < data.numNodes; ++i) {
          const double toSide = sumTeleportation[sides.linkedFrom(i)];
          nextFlow[i] = data.nodeTeleportWeights[i] * (prior.leavesOutSelf() ? toSide - alpha[i] * data.nodeFlow[i] : toSide);
        }
        steps.addStep(nextFlow, [&](double& sum, unsigned int source, double probability) {
          const double flow = linkRate[source] * probability * data.nodeFlow[source];
          sum += flow;
        });
        return data.advanceFlow(nextFlow, data.numNodes, iter, "ranks");
      };
      data.convergence = iterateToStationaryFlow(config, data.nodeFlow, iteration);
    }

    // The walk is stationary where each node has flow in proportion to the weight of its links,
    // those of the prior too
    void setStationaryFlow(FlowWorkspace& data, const LinkWeightPerNode& links, const LinkPrior& prior)
    {
      double sumPriorWeight = 0.0;
      for (unsigned int i = 0; i < data.numNodes; ++i)
        sumPriorWeight += prior.outWeight(i);
      for (unsigned int i = 0; i < data.numNodes; ++i)
        data.nodeFlow[i] = (links.weight[i] + prior.outWeight(i)) / (data.sumWeightedDegree + sumPriorWeight);
    }

    // From the flow of the nodes. The links have the probability of a step along them.
    void setDirectedLinkFlow(FlowWorkspace& data, const StepRates& rates)
    {
      for (auto& link : data.flowLinks)
        link.flow *= rates.links[link.source] * data.nodeFlow[link.source];
    }

    void setUndirectedLinkFlow(FlowWorkspace& data, const StepRates& rates)
    {
      for (auto& link : data.flowLinks) {
        // Both directions of an undirected link, but a self-link has only one, as in
        // calcUndirectedFlow()
        const double numDirections = link.source != link.target ? 2 : 1;
        link.flow *= rates.links[link.source] * data.nodeFlow[link.source] * numDirections;
      }
    }

    void setTeleportFlow(FlowWorkspace& data, const StepRates& rates)
    {
      data.nodeTeleportFlow.resize(data.numNodes);
      std::transform(data.nodeFlow.begin(), data.nodeFlow.end(), rates.teleportation.begin(), data.nodeTeleportFlow.begin(), std::multiplies<double>());
    }

    void setUniformFlow(FlowWorkspace& data)
    {
      const auto uniformFlow = 1.0 / data.numNodes;
      data.nodeFlow.assign(data.numNodes, uniformFlow);
      data.nodeTeleportWeights.assign(data.numNodes, uniformFlow);
      data.nodeTeleportFlow.assign(data.numNodes, uniformFlow);
    }

  } // namespace

  void calcDirectedRegularizedFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    data.method = "directed regularized flow";
    data.teleportation = "recorded, Bayesian prior to nodes";
    if (network.numLinks() == 0) {
      setUniformFlow(data);
      return;
    }
    const NodeSides sides(data, network.isBipartite());
    data.teleportsToOtherSide = sides.isBipartite();

    const DirectedLinkWeights links = directedLinkWeights(data);
    // Average link weight sum(s_in + s_out) / sum(k_in + k_out) (Eq. 13 in Smiljanić et al. 2021).
    // Every link is one out-link and one in-link, a self-link too, as in the link weights,
    // so this is not the undirected data.sumWeightedDegree / sumDegree.
    const double averageWeight = data.sumLinkWeight / network.numLinks();
    const LinkPrior prior(priorRate(network, sides, config) / averageWeight, sides, links.out.means(), links.in.means(), config.noSelfLinks);

    const StepRates rates = stepRates(prior, links.out.weight);
    setTeleportWeights(data, prior);

    ListedLinks { data.flowLinks }.divideBySource(data.sumLinkOutWeight);
    walkToStationaryFlow(data, rates, prior, config);
    setDirectedLinkFlow(data, rates);
    setTeleportFlow(data, rates);
  }

  void calcUndirectedRegularizedFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    data.method = "undirected regularized flow";
    data.teleportation = "recorded, Bayesian prior to nodes";
    // An undirected run reads a link a b and its opposite link b a as one link
    const unsigned int sumDegree = network.sumDegree();
    if (sumDegree == 0) {
      setUniformFlow(data);
      return;
    }
    const NodeSides sides(data, network.isBipartite());
    data.teleportsToOtherSide = sides.isBipartite();

    const LinkWeightPerNode links = undirectedLinkWeights(data);
    const double averageWeight = data.sumWeightedDegree / sumDegree;
    const LinkPrior prior(priorRate(network, sides, config) / averageWeight, sides, links.means(), links.means(), config.noSelfLinks);

    const StepRates rates = stepRates(prior, links.weight);
    setTeleportWeights(data, prior);

    ListedLinks { data.flowLinks }.divideBySource(data.sumLinkOutWeight);
    setStationaryFlow(data, links, prior);
    setUndirectedLinkFlow(data, rates);
    setTeleportFlow(data, rates);
  }

} // namespace flow
} // namespace infomap
