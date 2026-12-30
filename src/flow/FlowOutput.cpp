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
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../network/StateNetwork.h"
#include "../config/Config.h"
#include <numeric>

namespace infomap {
namespace flow {

  namespace {

    struct FlowSums {
      double node = 0.0;
      double link = 0.0;
      double teleportation = 0.0; // To any node, and not only within a layer or to the other side
    };

    double writeLinkFlow(const FlowWorkspace& data, StateNetwork& network)
    {
      // The flow is on the network already, as the two flow scales of each node
      if (network.haveImplicitLinks())
        return network.sumLinkFlow();

      double sumLinkFlow = 0.0;
      unsigned int linkIndex = 0;
      auto featureLinkIndex = data.bipartiteLinkStartIndex;
      const CsrLinks& links = network.links();
      for (unsigned int srcIdx = 0; srcIdx < network.numNodes(); ++srcIdx) {
        const bool isFeatureNode = network.isBipartite() && network.nodeId(srcIdx) >= network.bipartiteStartId();
        auto& flowIndex = isFeatureNode ? featureLinkIndex : linkIndex;
        for (const auto e : links.row(srcIdx)) {
          const double flow = data.flowLinks[flowIndex++].flow;
          network.setLinkFlow(e, flow);
          sumLinkFlow += flow;
        }
      }
      return sumLinkFlow;
    }

    void writeNodeFlow(const FlowWorkspace& data, StateNetwork& network, const Config& config, FlowSums& sums)
    {
      const bool teleportsWithinLayers = config.isRegularizedMultilayerFlow();

      network.updateNodeFlow([&](StateNetwork::StateNode& node, unsigned int srcIdx) {
        const auto nodeIndex = data.nodeIndices[srcIdx];
        node.flow = data.nodeFlow[nodeIndex];
        node.teleportWeight = data.nodeTeleportWeights[nodeIndex];
        node.teleFlow = !data.nodeTeleportFlow.empty() ? data.nodeTeleportFlow[nodeIndex] : data.nodeFlow[nodeIndex] * (data.nodeOutDegree[nodeIndex] == 0 ? 1 : config.teleportationProbability);
        node.teleportsWithinLayer = teleportsWithinLayers;
        node.teleportsToOtherSide = data.teleportsToOtherSide;
        if (node.canLandAnywhere())
          sums.teleportation += node.teleFlow;
        sums.node += node.flow;
      });
    }

    // All that teleports from a node leaves it, and all that lands on it comes from the other side
    void teleportToOtherSide(FlowWorkspace& data)
    {
      const auto features = data.nodeTeleportFlow.begin() + data.bipartiteStartIndex;
      const double fromPrimary = std::accumulate(data.nodeTeleportFlow.begin(), features, 0.0);
      const double fromFeatures = std::accumulate(features, data.nodeTeleportFlow.end(), 0.0);
      data.exitFlow = data.nodeTeleportFlow;
      for (unsigned int i = 0; i < data.numNodes; ++i)
        data.enterFlow[i] = (i < data.bipartiteStartIndex ? fromFeatures : fromPrimary) * data.nodeTeleportWeights[i];
    }

    // What enters and exits each node as a module of its own: the flow on its links, but the one to
    // itself, and the teleportation from and to other nodes
    void writeEnterExitFlow(FlowWorkspace& data, StateNetwork& network, const Config& config, double sumTeleFlow)
    {
      // The regularized multilayer flow has the teleportation already, which stays within each layer
      if (data.enterFlow.empty()) {
        data.enterFlow.assign(data.numNodes, 0.0);
        data.exitFlow.assign(data.numNodes, 0.0);
        if (data.teleportsToOtherSide) {
          teleportToOtherSide(data);
        } else if (config.usesRegularizedFlow() || config.recordsTeleportation()) {
          data.forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
            data.exitFlow[nodeIndex] = node.teleFlow * (1.0 - node.teleportWeight);
            data.enterFlow[nodeIndex] = (sumTeleFlow - node.teleFlow) * node.teleportWeight;
          });
        }
      }

      const bool isUndirected = config.isUndirectedClustering();
      network.forEachCodedLink([&](unsigned int srcIdx, unsigned int targetIdx, double flow) {
        if (srcIdx == targetIdx)
          return;
        const auto source = data.nodeIndices[srcIdx];
        const auto target = data.nodeIndices[targetIdx];
        if (isUndirected) {
          // Half of the flow goes in each direction
          flow /= 2;
          data.exitFlow[target] += flow;
          data.enterFlow[source] += flow;
        }
        data.exitFlow[source] += flow;
        data.enterFlow[target] += flow;
      });

      network.updateNodeFlow([&](StateNetwork::StateNode& node, unsigned int index) {
        node.enterFlow = data.enterFlow[data.nodeIndices[index]];
        node.exitFlow = data.exitFlow[data.nodeIndices[index]];
      });
    }

    void printSummary(const FlowWorkspace& data, const Config& config, const FlowSums& sums)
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
      console.metric("Node flow sum", text::toPrecision(sums.node));
      console.metric("Link flow sum", text::toPrecision(sums.link));
    }

  } // namespace

  void writeFlow(FlowWorkspace& data, StateNetwork& network, const Config& config) noexcept
  {
    FlowSums sums;
    sums.link = writeLinkFlow(data, network);
    writeNodeFlow(data, network, config, sums);

    network.setNodeMarkovTimes(calcNodeMarkovTimes(network, config), config.isUndirectedFlow());
    writeEnterExitFlow(data, network, config, sums.teleportation);

    printSummary(data, config, sums);
  }

} // namespace flow
} // namespace infomap
