/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowOutput.h"
#include "FlowWorkspace.h"
#include "MarkovTime.h"
#include "../network/ImplicitLinks.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../network/StateNetwork.h"
#include "../config/Config.h"

#include <array>
#include <cstddef>
#include <numeric>

namespace infomap {
namespace flow {

  namespace {

    void addLinkFlow(NetworkFlow& flow, const FlowWorkspace& data, const StateNetwork& network)
    {
      if (data.factoredLinkFlow) {
        const ImplicitLinks& links = network.implicitLinks();
        flow.factoredLinks = data.factoredLinkFlow;
        for (unsigned int source = 0; source < links.numNodes(); ++source)
          flow.sumLinkFlow += links.outFlow(source, *flow.factoredLinks);
        return;
      }

      flow.links.reserve(network.numLinks());
      std::size_t linkIndex = 0;
      std::size_t featureLinkIndex = data.bipartiteLinkStartIndex;
      for (unsigned int source = 0; source < network.numNodes(); ++source) {
        const bool isFeatureNode = network.isBipartite() && network.nodeId(source) >= network.bipartiteStartId();
        auto& next = isFeatureNode ? featureLinkIndex : linkIndex;
        for (unsigned int i = network.outDegree(source); i > 0; --i)
          flow.links.push_back(data.flowLinks[next++].flow);
      }
      flow.sumLinkFlow = std::accumulate(flow.links.cbegin(), flow.links.cend(), 0.0);
    }

    void addNodeFlow(NetworkFlow& flow, const FlowWorkspace& data, const Config& config)
    {
      flow.teleportsWithinLayers = config.isRegularizedMultilayerFlow();
      flow.teleportsToOtherSide = data.teleportsToOtherSide;
      flow.nodes.reserve(data.numNodes);
      for (const auto nodeIndex : data.nodeIndices) {
        NetworkFlow::Node node;
        node.flow = data.nodeFlow[nodeIndex];
        node.teleportWeight = data.nodeTeleportWeights[nodeIndex];
        node.teleportFlow = !data.nodeTeleportFlow.empty() ? data.nodeTeleportFlow[nodeIndex] : data.nodeFlow[nodeIndex] * (data.nodeOutDegree[nodeIndex] == 0 ? 1 : config.teleportationProbability);
        flow.nodes.push_back(node);
      }
    }

    // All that teleports from a node leaves it, and all that lands on it comes from the other side
    void addTeleportationToOtherSide(NetworkFlow& flow, const FlowWorkspace& data)
    {
      const auto sideOf = [&data](unsigned int nodeIndex) { return nodeIndex < data.bipartiteStartIndex ? 0U : 1U; };
      std::array<double, 2> fromSide {};
      for (std::size_t i = 0; i < flow.nodes.size(); ++i)
        fromSide[sideOf(data.nodeIndices[i])] += flow.nodes[i].teleportFlow;
      for (std::size_t i = 0; i < flow.nodes.size(); ++i) {
        auto& node = flow.nodes[i];
        node.exitFlow = node.teleportFlow;
        node.enterFlow = fromSide[1 - sideOf(data.nodeIndices[i])] * node.teleportWeight;
      }
    }

    // What the teleportation between nodes adds to what enters and exits each node
    void addTeleportationAcrossNodes(NetworkFlow& flow, const FlowWorkspace& data, const Config& config)
    {
      // The regularized multilayer flow has worked it out already, as it stays within each layer
      if (!data.enterFlow.empty()) {
        for (std::size_t i = 0; i < flow.nodes.size(); ++i) {
          flow.nodes[i].enterFlow = data.enterFlow[data.nodeIndices[i]];
          flow.nodes[i].exitFlow = data.exitFlow[data.nodeIndices[i]];
        }
        return;
      }
      if (flow.teleportsToOtherSide) {
        addTeleportationToOtherSide(flow, data);
        return;
      }
      if (!config.usesRegularizedFlow() && !config.recordsTeleportation())
        return;
      // Between any nodes, and not only within a layer
      const double sumTeleportFlow = flow.teleportsWithinLayers ? 0.0 : std::accumulate(flow.nodes.cbegin(), flow.nodes.cend(), 0.0, [](double sum, const NetworkFlow::Node& node) { return sum + node.teleportFlow; });
      for (auto& node : flow.nodes) {
        node.exitFlow = node.teleportFlow * (1.0 - node.teleportWeight);
        node.enterFlow = (sumTeleportFlow - node.teleportFlow) * node.teleportWeight;
      }
    }

    // What enters and exits each node as a module of its own: the flow on its links, but the one to
    // itself, and the teleportation from and to other nodes
    void addEnterExitFlow(NetworkFlow& flow, const FlowWorkspace& data, const StateNetwork& network, const Config& config)
    {
      addTeleportationAcrossNodes(flow, data, config);

      const bool isUndirected = config.isUndirectedClustering();
      flow.forEachCodedLink(network, [&](unsigned int sourceIndex, unsigned int targetIndex, double linkFlow) {
        if (sourceIndex == targetIndex)
          return;
        auto& source = flow.nodes[sourceIndex];
        auto& target = flow.nodes[targetIndex];
        if (isUndirected) {
          // Half of the flow goes in each direction
          linkFlow /= 2;
          target.exitFlow += linkFlow;
          source.enterFlow += linkFlow;
        }
        source.exitFlow += linkFlow;
        target.enterFlow += linkFlow;
      });
    }

    void printSummary(const FlowWorkspace& data, const Config& config, const NetworkFlow& flow)
    {
      Console console;
      console.section("Flow");
      console.metric("Model", text::stringify(config.flowModel));
      console.metric("Method", data.method.empty() ? "standard" : data.method);
      if (!data.teleportation.empty())
        console.metric("Teleportation", data.teleportation);
      if (data.convergence.haveIteration) {
        console.metric(data.convergence.converged ? "PageRank" : "PageRank warning",
                       fmt::format(FMT_STRING("{} iterations, error {}"), data.convergence.iterations, text::toPrecision(data.convergence.error)));
      }
      for (const auto& note : data.notes)
        console.status("Note", note);
      const double sumNodeFlow = std::accumulate(flow.nodes.cbegin(), flow.nodes.cend(), 0.0, [](double sum, const NetworkFlow::Node& node) { return sum + node.flow; });
      console.metric("Node flow sum", text::toPrecision(sumNodeFlow));
      console.metric("Link flow sum", text::toPrecision(flow.sumLinkFlow));
    }

  } // namespace

  NetworkFlow makeNetworkFlow(const FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    NetworkFlow flow;
    flow.network = &network;
    flow.networkRevision = network.revision();
    flow.convergence = data.convergence;
    addLinkFlow(flow, data, network);
    addNodeFlow(flow, data, config);

    flow.markovTimes = calcNodeMarkovTimes(network, flow.nodes, config);
    flow.linksTakeSmallerMarkovTime = config.isUndirectedFlow();
    addEnterExitFlow(flow, data, network, config);

    printSummary(data, config, flow);
    return flow;
  }

} // namespace flow
} // namespace infomap
