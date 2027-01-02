/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCalculator.h"
#include "FlowIteration.h"
#include "FlowWorkspace.h"
#include "FlowModels.h"
#include "FlowOutput.h"
#include "NetworkFlow.h"
#include "../config/Config.h"
#include "../network/StateNetwork.h"
#include <stdexcept>

namespace infomap {
namespace flow {

  namespace {

    // The option sets how the expansion links the layers. Links between layers that the input gives
    // are steps like any other.
    bool relaxesToSelf(const StateNetwork& network, const Config& config)
    {
      return config.multilayerRelaxToSelf && !config.regularized && config.isMultilayerNetwork() && network.isExpandedFromLayers();
    }

    // Only the directed model's flow is worked out on links in factored form
    bool followsImplicitLinks(const StateNetwork& network, const Config& config)
    {
      return config.flowModel == FlowModel::directed && !config.regularized && !network.isBipartite() && !relaxesToSelf(network, config);
    }

    void calcFlowOfUndirectedModel(FlowWorkspace& data, const StateNetwork& network, const Config& config)
    {
      if (!config.regularized)
        calcUndirectedFlow(data);
      else if (config.isMultilayerNetwork())
        throw std::runtime_error("Undirected regularized multilayer flow is not implemented.");
      else
        calcUndirectedRegularizedFlow(data, network, config);
    }

    void calcFlowOfDirectedModel(FlowWorkspace& data, const StateNetwork& network, const Config& config)
    {
      if (network.isBipartite() && config.bipartiteTeleportation)
        calcDirectedBipartiteFlow(data, network, config);
      else if (config.regularized && config.isMultilayerNetwork())
        calcDirectedRegularizedMultilayerFlow(data, network, config);
      else if (config.isRegularizedMemoryFlow())
        calcDirectedRegularizedMemoryFlow(data, network, config);
      else if (config.regularized)
        calcDirectedRegularizedFlow(data, network, config);
      else if (relaxesToSelf(network, config))
        calcDirectedRelaxToSelfFlow(data, network, config);
      else
        calcDirectedFlow(data, network, config);
    }

    // Returns whether the node flow is still to be normalized
    bool calcFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
    {
      switch (config.flowModel) {
      case FlowModel::undirected:
        calcFlowOfUndirectedModel(data, network, config);
        return false;
      case FlowModel::directed:
        calcFlowOfDirectedModel(data, network, config);
        return false;
      case FlowModel::undirdir:
      case FlowModel::outdirdir:
        calcDirdirFlow(data, config);
        return true;
      case FlowModel::rawdir:
        calcRawdirFlow(data);
        return true;
      case FlowModel::precomputed:
        usePrecomputedFlow(data, network);
        return true;
      }
      return false;
    }

    // What the kind of network, and not the flow model, does to the flow
    void adjustFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config, bool normalizeNodeFlow)
    {
      if (network.isBipartite() && adjustBipartiteFlow(data, config))
        normalizeNodeFlow = true;

      if (relaxesToSelf(network, config) && !network.isBipartite())
        relayInterLayerFlow(data, network);

      if (config.useNodeWeightsAsFlow) {
        data.notes.push_back("Using node weights as flow");
        data.forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) { data.nodeFlow[nodeIndex] = node.weight; });
        normalizeNodeFlow = true;
      }

      if (normalizeNodeFlow)
        normalize(data.nodeFlow);
    }

  } // namespace

  void arrangeLinks(StateNetwork& network, const Config& config)
  {
    network.finalizeLinks();
    // The undirected coding reads a link a b and its opposite link b a as one link. The multilayer
    // expansion lists undirected links in both directions itself, so its links are read as entered.
    network.useUndirectedLinkView(config.flowModel == FlowModel::undirected && !config.isMultilayerNetwork());
    if (network.haveImplicitLinks() && !followsImplicitLinks(network, config)) {
      network.materializeImplicitLinks();
      network.finalizeLinks();
    }
  }

  NetworkFlow calculateFlow(const StateNetwork& network, const Config& config)
  {
    FlowWorkspace data(network);
    bool normalizeNodeFlow = false;
    if (network.haveImplicitLinks()) {
      if (!followsImplicitLinks(network, config))
        throw std::logic_error("The flow model reads the links one by one, and they are in factored form");
      calcDirectedImplicitFlow(data, network, config);
    } else {
      data.readLinks(network, config);
      normalizeNodeFlow = calcFlow(data, network, config);
    }

    adjustFlow(data, network, config, normalizeNodeFlow);
    return makeNetworkFlow(data, network, config);
  }

} // namespace flow
} // namespace infomap
