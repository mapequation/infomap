/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowOutput.h"
#include "FlowWorkspace.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../network/StateNetwork.h"
#include "../config/Config.h"

namespace infomap {
namespace flow {

  namespace {

    struct FlowSums {
      double node = 0.0;
      double link = 0.0;
      double teleportation = 0.0; // Between any nodes, and not only within a layer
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
        for (unsigned int e = links.rowBegin(srcIdx); e < links.rowEnd(srcIdx); ++e) {
          const double flow = data.flowLinks[flowIndex++].flow;
          network.setLinkFlow(e, flow);
          sumLinkFlow += flow;
        }
      }
      return sumLinkFlow;
    }

    void writeNodeFlow(FlowWorkspace& data, StateNetwork& network, const Config& config, FlowSums& sums)
    {
      const bool teleportsWithinLayers = config.isMultilayerNetwork() && config.regularized;

      // Empty for links in factored form
      const CsrLinks& links = network.links();

      network.updateNodeFlow([&](StateNetwork::StateNode& node, unsigned int srcIdx) {
        const auto nodeIndex = data.nodeIndices[srcIdx];
        node.flow = data.nodeFlow[nodeIndex];
        node.teleportWeight = data.nodeTeleportWeights[nodeIndex];
        node.teleFlow = !data.nodeTeleportFlow.empty() ? data.nodeTeleportFlow[nodeIndex] : data.nodeFlow[nodeIndex] * (data.nodeOutDegree[nodeIndex] == 0 ? 1 : config.teleportationProbability);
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

        sums.teleportation += teleFlow;
        sums.node += node.flow;
      });
    }

    void calcEnterExitFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
    {
      data.enterFlow.assign(data.numNodes, 0);
      data.exitFlow.assign(data.numNodes, 0);
      double alpha = config.teleportationProbability;
      double sumDanglingFlow = 0.0;
      for (unsigned int i = 0; i < data.numNodes; ++i) {
        if (data.nodeOutDegree[i] == 0) {
          sumDanglingFlow += data.nodeFlow[i];
        }
      }
      const CsrLinks& links = network.links(); // empty for links in factored form
      unsigned int networkIndex = 0;
      for (const auto& nodeIt : network.nodes()) {
        const auto& node = nodeIt.second;
        const auto srcIdx = networkIndex++;
        const auto sourceIndex = data.nodeIndices[srcIdx];
        double danglingFlow = network.isDangling(srcIdx) ? node.flow : 0.0;
        if (config.recordsTeleportation()) {
          // Don't let self-teleportation add to the enter/exit flow (i.e. multiply with (1.0 - node.data.teleportWeight))
          data.exitFlow[sourceIndex] += alpha * node.flow * (1.0 - node.teleportWeight);
          data.enterFlow[sourceIndex] += (alpha * (1.0 - node.flow) + (1 - alpha) * (sumDanglingFlow - danglingFlow)) * node.teleportWeight;
        }
        for (unsigned int e = links.rowBegin(srcIdx); e < links.rowEnd(srcIdx); ++e) {
          const auto targetIndex = data.nodeIndices[links.target(e)];
          data.exitFlow[sourceIndex] += links.flow(e);
          data.enterFlow[targetIndex] += links.flow(e);
        }
        if (network.haveImplicitLinks()) {
          // Links in factored form are not in the arrays above
          data.exitFlow[sourceIndex] += data.implicitLinkExitFlow[srcIdx];
          data.enterFlow[sourceIndex] += data.implicitLinkEnterFlow[srcIdx];
        }
      }
    }

    void calcRegularizedEnterExitFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config, double sumTeleFlow)
    {
      // The links plus the teleportation to and from other nodes, as
      // initEnterExitFlow() sets them on the leaves.
      data.enterFlow.assign(data.numNodes, 0);
      data.exitFlow.assign(data.numNodes, 0);
      const bool undirectedLinks = config.isUndirectedClustering();
      const CsrLinks& links = network.links();
      unsigned int networkIndex = 0;
      for (const auto& nodeIt : network.nodes()) {
        const auto& node = nodeIt.second;
        const auto srcIdx = networkIndex++;
        const auto sourceIndex = data.nodeIndices[srcIdx];
        data.exitFlow[sourceIndex] += node.teleFlow * (1.0 - node.teleportWeight);
        data.enterFlow[sourceIndex] += (sumTeleFlow - node.teleFlow) * node.teleportWeight;
        for (unsigned int e = links.rowBegin(srcIdx); e < links.rowEnd(srcIdx); ++e) {
          if (links.target(e) == srcIdx)
            continue;
          const auto targetIndex = data.nodeIndices[links.target(e)];
          const double flow = undirectedLinks ? links.flow(e) / 2 : links.flow(e);
          data.exitFlow[sourceIndex] += flow;
          data.enterFlow[targetIndex] += flow;
          if (undirectedLinks) {
            data.exitFlow[targetIndex] += flow;
            data.enterFlow[sourceIndex] += flow;
          }
        }
      }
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

    // The regularized multilayer flow has these already
    if (data.enterFlow.empty()) {
      if (!config.isUndirectedClustering() && !config.usesRegularizedFlow()) {
        calcEnterExitFlow(data, network, config);
      } else if (config.usesRegularizedFlow() && !config.isMultilayerNetwork()) {
        calcRegularizedEnterExitFlow(data, network, config, sums.teleportation);
      }
    }

    // Save enter/exit flow on nodes
    if (!data.enterFlow.empty()) {
      network.updateNodeFlow([&](StateNetwork::StateNode& node, unsigned int index) {
        node.enterFlow = data.enterFlow[data.nodeIndices[index]];
        node.exitFlow = data.exitFlow[data.nodeIndices[index]];
      });
    }

    printSummary(data, config, sums);
  }

} // namespace flow
} // namespace infomap
