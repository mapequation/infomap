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
#include "LinkWeightPerNode.h"
#include "../network/StateNetwork.h"
#include "../config/Config.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {
namespace flow {

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER

  namespace {

    // Where the state nodes are. A node need not be in all layers (--multilayer-skip-absent-nodes).
    struct StateNodeLayers {
      unsigned int numPhysicalNodes = 0;
      std::vector<unsigned int> layer; // The layer index of each state node
      std::vector<unsigned int> numLayersOfNode; // The number of layers with its physical node
      std::vector<unsigned int> numNodesInLayer;
      std::vector<unsigned int> physicalId;
      std::vector<double> interLayerPrior; // The weight of the prior from each state node to each other layer
    };

    /**
     * The walk of the regularized flow on a multilayer network.
     *
     * Each step has two parts. First the walker may go to its physical node in another layer, by the
     * prior between the layers, which is not recorded. Then it goes on within the layer, along a link
     * or by teleportation. A link that the input gives between the layers is a step of its own. The
     * weight that a link to the same physical node has beyond that of the prior is such a link.
     *
     * The prior that the teleportation follows is that of the regularized flow on one layer: the weight from
     * state node i to j in the same layer is c_ij = (sum_kappa / sum_sigma) * u_out(i) * u_in(j),
     * where u is the mean weight of a node's links. Everything is measured within the layer, so that
     * the weights of a layer set its own prior.
     *
     * With a zero intra-layer prior there is nothing to regularize within a layer. The step within
     * the layer then falls back to the unregularized flow model: only nodes with no link to follow
     * teleport, to links and not to nodes, and it is not recorded.
     */
    class RegularizedMultilayerWalk {
    public:
      // Makes the weights of the links into step probabilities
      RegularizedMultilayerWalk(const Config& config, const StateNodeLayers& nodes, std::vector<FlowLink>& links)
          : m_nodes(nodes), m_links(links), m_numNodes(static_cast<unsigned int>(nodes.layer.size())), m_outLinks(m_numNodes), m_interOutWeight(m_numNodes, 0.0), m_priorRate(m_numNodes, 0.0), m_hasGivenLinks(m_numNodes, false), m_priorIsZero(config.regularizationStrength * config.intraRegularizationStrength == 0.0)
      {
        const LinkWeightPerNode inLinks = gatherLinkWeights();
        setPrior(config, inLinks);
        const auto sumWeight = setRates();
        // A link within a layer has its share of the step along links there, and a link between the
        // layers its share of all flow of the node
        for (std::size_t k = 0; k < links.size(); ++k) {
          const auto source = links[k].source;
          links[k].flow /= isInterLayer(k) ? sumWeight[source] : m_outLinks.weight[source];
        }
      }

      // The flow after a step from the given flow
      void step(const std::vector<double>& flow, std::vector<double>& next)
      {
        stepBetweenLayers(flow);
        teleportWithinLayers(flow, next);
        followLinks(flow, next);
      }

      // The flow of a node in the part of the step within its layer. The part between the layers is
      // the one of the last step.
      double flowWithinLayer(unsigned int node, const std::vector<double>& flow) const
      {
        return (1 - m_interRate[node]) * flow[node] + m_flowFromLayers[node];
      }

      // The flow along a link that ends in a visit: all but that of the prior between the layers
      double recordedLinkFlow(std::size_t k, const std::vector<double>& flow) const
      {
        const auto& link = m_links[k];
        return isInterLayer(k) ? (link.flow - priorRate(link)) * flow[link.source] : linkRate(link.source) * link.flow * flowWithinLayer(link.source, flow);
      }

      // The flow along a link that is not recorded
      double unrecordedLinkFlow(std::size_t k, const std::vector<double>& flow) const
      {
        return isInterLayer(k) ? priorRate(m_links[k]) * flow[m_links[k].source] : 0.0;
      }

      // The flow that follows links, if the teleportation within the layers is not recorded.
      // 0 if it is, or if no node has a link to follow.
      double unrecordedStepFlow(const std::vector<double>& flow) const
      {
        double movingFlow = 0.0;
        for (std::size_t k = 0; m_priorIsZero && k < m_links.size(); ++k)
          movingFlow += recordedLinkFlow(k, flow);
        return movingFlow;
      }

      double alpha(unsigned int node) const { return m_alpha[node]; }
      double teleportationInLayerOf(unsigned int node) const { return m_layerTeleportation[m_nodes.layer[node]]; }
      const std::vector<double>& teleportWeights() const { return m_teleportWeights; }

      // The share of the step within the layer that follows links: 1 less the teleportation rate
      // before it was inflated for no self-teleportation
      double linkRate(unsigned int node) const
      {
        return 1 - m_alpha[node] * (m_avoidsItself[node] ? 1 - m_teleportWeights[node] : 1);
      }

    private:
      // A self-link counts as one, so that its step goes on within the layer
      bool isInterLayer(std::size_t k) const
      {
        const auto& link = m_links[k];
        return link.source == link.target || m_nodes.layer[link.source] != m_nodes.layer[link.target];
      }

      // The part of the weight of a link between the layers that is from the prior. The rest is given.
      double priorWeightOf(const FlowLink& link) const
      {
        if (link.source == link.target)
          return link.flow;
        return m_nodes.physicalId[link.source] == m_nodes.physicalId[link.target] ? std::min(link.flow, m_nodes.interLayerPrior[link.source]) : 0.0;
      }

      // The same as a share of all flow of the source
      double priorRate(const FlowLink& link) const
      {
        if (link.source == link.target)
          return link.flow;
        return m_nodes.physicalId[link.source] == m_nodes.physicalId[link.target] ? std::min(link.flow, m_priorRate[link.source]) : 0.0;
      }

      // Returns the weight of the links into each node within its layer
      LinkWeightPerNode gatherLinkWeights()
      {
        LinkWeightPerNode inLinks(m_numNodes);
        for (std::size_t k = 0; k < m_links.size(); ++k) {
          const auto& link = m_links[k];
          if (isInterLayer(k)) {
            m_interOutWeight[link.source] += link.flow;
            if (link.flow > priorWeightOf(link))
              m_hasGivenLinks[link.source] = true;
          } else {
            m_outLinks.add(link.source, link.flow);
            inLinks.add(link.target, link.flow);
          }
        }
        m_sumOutWeight.assign(m_nodes.numNodesInLayer.size(), 0.0);
        for (unsigned int i = 0; i < m_numNodes; ++i)
          m_sumOutWeight[m_nodes.layer[i]] += m_outLinks.weight[i];
        return inLinks;
      }

      void setPrior(const Config& config, const LinkWeightPerNode& inLinks)
      {
        const auto numLayers = static_cast<unsigned int>(m_sumOutWeight.size());
        const auto layerOf = [this](unsigned int node) { return m_nodes.layer[node]; };
        const auto meanOutWeight = m_outLinks.means(numLayers, layerOf);
        const auto meanInWeight = inLinks.means(numLayers, layerOf);
        std::vector<double> sumMeanInWeight(numLayers, 0.0);
        std::vector<double> sumDegree(numLayers, 0.0);
        std::vector<double> sumWeight(numLayers, 0.0);
        for (unsigned int i = 0; i < m_numNodes; ++i) {
          const auto layer = layerOf(i);
          sumMeanInWeight[layer] += meanInWeight[i];
          sumDegree[layer] += inLinks.numLinks[i] + m_outLinks.numLinks[i];
          sumWeight[layer] += inLinks.weight[i] + m_outLinks.weight[i];
        }

        m_priorOutWeight.resize(m_numNodes);
        m_teleportWeights.resize(m_numNodes);
        m_avoidsItself.resize(m_numNodes);
        for (unsigned int i = 0; i < m_numNodes; ++i) {
          const auto layer = layerOf(i);
          // ln(N) / (L_i N) keeps the connectivity that the prior gives between physical nodes at
          // the threshold ln(N) / N. A node in fewer layers gets a higher rate in each, as the pair
          // has fewer layers to meet in.
          const double rate = config.regularizationStrength * config.intraRegularizationStrength * std::log(m_nodes.numPhysicalNodes) / (static_cast<double>(m_nodes.numLayersOfNode[i]) * m_nodes.numPhysicalNodes);
          const double inverseMeanWeight = sumWeight[layer] > 0 ? sumDegree[layer] / sumWeight[layer] : 1.0;
          const double sumTargets = config.noSelfLinks ? sumMeanInWeight[layer] - meanInWeight[i] : sumMeanInWeight[layer];
          m_priorOutWeight[i] = rate * inverseMeanWeight * meanOutWeight[i] * sumTargets;

          const double targetWeight = m_priorIsZero ? m_outLinks.weight[i] : meanInWeight[i];
          const double sumTargetWeight = m_priorIsZero ? m_sumOutWeight[layer] : sumMeanInWeight[layer];
          m_teleportWeights[i] = sumTargetWeight > 0 ? targetWeight / sumTargetWeight : 1.0 / m_nodes.numNodesInLayer[layer];
          // A node that is the only target in its layer has nowhere else to go
          m_avoidsItself[i] = config.noSelfLinks && m_teleportWeights[i] < 1.0;
        }
      }

      // Returns the weight of all links of each node, with the prior
      std::vector<double> setRates()
      {
        std::vector<double> sumWeights(m_numNodes);
        m_alpha.resize(m_numNodes);
        m_interRate.resize(m_numNodes);
        for (unsigned int i = 0; i < m_numNodes; ++i) {
          // A node without links in its layer still has to pass on the flow that it gets from its
          // counterparts in other layers, also with a zero prior
          const bool hasLinks = m_outLinks.numLinks[i] > 0;
          m_alpha[i] = hasLinks ? m_priorOutWeight[i] / (m_priorOutWeight[i] + m_outLinks.weight[i]) : 1;
          // Inflate to adjust for no self-teleportation, as in calcDirectedRegularizedFlow()
          if (m_avoidsItself[i])
            m_alpha[i] /= 1 - m_teleportWeights[i];

          // Without given links or a prior within the layers, the teleportation has to stand in for
          // them against the step between the layers, with the weight of a typical node in the layer.
          // That step would else take all flow of the node, only because nothing was observed at it.
          const auto layer = m_nodes.layer[i];
          const double weightWithinLayer = m_priorIsZero && !hasLinks && !m_hasGivenLinks[i]
              ? m_sumOutWeight[layer] / m_nodes.numNodesInLayer[layer]
              : m_outLinks.weight[i] + m_priorOutWeight[i];
          const double sumWeight = m_interOutWeight[i] + weightWithinLayer;
          // An isolated node without a prior has no flow to distribute
          m_interRate[i] = sumWeight == 0 ? 0 : m_interOutWeight[i] / sumWeight;
          m_priorRate[i] = sumWeight == 0 ? 0 : m_nodes.interLayerPrior[i] / sumWeight;
          sumWeights[i] = sumWeight;
        }
        return sumWeights;
      }

      void stepBetweenLayers(const std::vector<double>& flow)
      {
        m_flowFromLayers.assign(m_numNodes, 0.0);
        for (std::size_t k = 0; k < m_links.size(); ++k) {
          const auto& link = m_links[k];
          if (isInterLayer(k))
            m_flowFromLayers[link.target] += priorRate(link) * flow[link.source];
        }
      }

      // Sets the flow of each node to what teleports there
      void teleportWithinLayers(const std::vector<double>& flow, std::vector<double>& next)
      {
        m_layerTeleportation.assign(m_sumOutWeight.size(), 0.0);
        for (unsigned int i = 0; i < m_numNodes; ++i)
          m_layerTeleportation[m_nodes.layer[i]] += m_alpha[i] * flowWithinLayer(i, flow);
        for (unsigned int i = 0; i < m_numNodes; ++i) {
          // Without self-teleportation a node receives the teleportation of the other nodes in its
          // layer: the layer's total less its own
          const double ownTeleportation = m_avoidsItself[i] ? m_alpha[i] * flowWithinLayer(i, flow) : 0;
          next[i] = m_teleportWeights[i] * (m_layerTeleportation[m_nodes.layer[i]] - ownTeleportation);
        }
      }

      // Adds to the flow of each node what comes along links and is recorded
      void followLinks(const std::vector<double>& flow, std::vector<double>& next) const
      {
        for (std::size_t k = 0; k < m_links.size(); ++k)
          next[m_links[k].target] += recordedLinkFlow(k, flow);
      }

      const StateNodeLayers& m_nodes;
      const std::vector<FlowLink>& m_links;
      unsigned int m_numNodes;

      LinkWeightPerNode m_outLinks; // Within the layer
      std::vector<double> m_interOutWeight; // Of the links from each node to other layers
      std::vector<double> m_priorRate; // The share of the flow of each node that the prior takes to each other layer
      std::vector<bool> m_hasGivenLinks; // Whether each node has links to other layers that are not from the prior
      std::vector<double> m_sumOutWeight; // Within each layer

      bool m_priorIsZero;
      std::vector<double> m_priorOutWeight;
      std::vector<double> m_teleportWeights; // The share of the teleportation in the layer that lands on each node
      std::vector<bool> m_avoidsItself; // Whether the node does not teleport to itself

      std::vector<double> m_alpha; // The teleportation rate of each node, in the part of the step within the layer
      std::vector<double> m_interRate; // The share of the flow of each node that goes to other layers first

      // Of the last step
      std::vector<double> m_flowFromLayers;
      std::vector<double> m_layerTeleportation;
    };

    StateNodeLayers findLayers(const FlowWorkspace& data, const StateNetwork& network)
    {
      StateNodeLayers nodes;
      nodes.numPhysicalNodes = network.numPhysicalNodes();
      std::unordered_map<unsigned int, unsigned int> layerIndex;
      for (const unsigned int layerId : network.layers())
        layerIndex.emplace(layerId, static_cast<unsigned int>(layerIndex.size()));
      nodes.layer.resize(data.numNodes);
      nodes.numNodesInLayer.assign(layerIndex.size(), 0);
      std::unordered_map<unsigned int, unsigned int> numLayersOfPhysicalNode;
      data.forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
        nodes.layer[nodeIndex] = layerIndex[node.layerId];
        ++nodes.numNodesInLayer[nodes.layer[nodeIndex]];
        ++numLayersOfPhysicalNode[node.physicalId];
      });
      nodes.physicalId = data.physicalIds(network);
      nodes.numLayersOfNode.reserve(data.numNodes);
      nodes.interLayerPrior.reserve(data.numNodes);
      for (const auto id : nodes.physicalId) {
        nodes.numLayersOfNode.push_back(numLayersOfPhysicalNode[id]);
        nodes.interLayerPrior.push_back(network.interLayerPrior(numLayersOfPhysicalNode[id]));
      }
      return nodes;
    }

    void walkToStationaryFlow(FlowWorkspace& data, RegularizedMultilayerWalk& walk, const Config& config)
    {
      data.nodeFlow.assign(data.numNodes, 1.0 / data.numNodes);
      std::vector<double> nextFlow(data.numNodes, 0.0);
      data.convergence = iterateToStationaryFlow(config, data.nodeFlow, [&](unsigned int iter) {
        walk.step(data.nodeFlow, nextFlow);
        return data.advanceFlow(nextFlow, data.numNodes, iter, "ranks", 1.0e-4);
      });
    }

    // stepFlow is what the recorded flow is normalized by. Returns the visits to each node by links.
    std::vector<double> setLinkFlow(FlowWorkspace& data, const RegularizedMultilayerWalk& walk, double stepFlow)
    {
      std::vector<double> visits(data.numNodes, 0.0);
      for (std::size_t k = 0; k < data.flowLinks.size(); ++k) {
        const double recorded = walk.recordedLinkFlow(k, data.nodeFlow) / stepFlow;
        data.flowLinks[k].flow = recorded + walk.unrecordedLinkFlow(k, data.nodeFlow);
        visits[data.flowLinks[k].target] += recorded;
      }
      return visits;
    }

    void setTeleportation(FlowWorkspace& data, const RegularizedMultilayerWalk& walk)
    {
      for (unsigned int i = 0; i < data.numNodes; ++i) {
        data.nodeTeleportFlow[i] = walk.alpha(i) * walk.flowWithinLayer(i, data.nodeFlow);
        data.exitFlow[i] = data.nodeTeleportFlow[i] * (1 - data.nodeTeleportWeights[i]);
        data.enterFlow[i] = (walk.teleportationInLayerOf(i) - data.nodeTeleportFlow[i]) * data.nodeTeleportWeights[i];
      }
    }

  } // namespace

  void calcDirectedRegularizedMultilayerFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    const StateNodeLayers nodes = findLayers(data, network);
    RegularizedMultilayerWalk walk(config, nodes, data.flowLinks);
    data.nodeTeleportWeights = walk.teleportWeights();
    walkToStationaryFlow(data, walk, config);

    // As in the unregularized flow model, unrecorded teleportation is left out of the last step,
    // and the flow that follows links is normalized
    const double unrecordedStepFlow = walk.unrecordedStepFlow(data.nodeFlow);
    const bool isRecorded = !(unrecordedStepFlow > 0);
    auto visits = setLinkFlow(data, walk, isRecorded ? 1.0 : unrecordedStepFlow);

    data.nodeTeleportFlow.assign(data.numNodes, 0.0);
    data.enterFlow.assign(data.numNodes, 0.0);
    data.exitFlow.assign(data.numNodes, 0.0);
    if (isRecorded)
      setTeleportation(data, walk);
    else
      data.nodeFlow = std::move(visits);
  }
#else
  void calcDirectedRegularizedMultilayerFlow(FlowWorkspace&, const StateNetwork&, const Config&)
  {
    throw std::runtime_error("Regularized multilayer flow requires building with FEATURES=regularized-multilayer.");
  }
#endif // INFOMAP_FEATURE_REGULARIZED_MULTILAYER

} // namespace flow
} // namespace infomap
