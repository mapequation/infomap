/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowWorkspace.h"
#include "FlowModels.h"
#include "../config/Config.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/InfomapError.h"
#include "../utils/format.h"
#include "../utils/infomath.h"
#include <numeric>

// The flow models that need no power iteration

namespace infomap {
namespace flow {

  void calcUndirectedFlow(FlowWorkspace& data) noexcept
  {
    data.method = "undirected links";

    // Flow is outgoing transition probability times source node flow
    // = w_ij / s_ij * s_ij / sum(s_ij) = w_ij / sum(s_ij)
    // Count twice for non-loops to cover flow in both directions
    // Assuming convention to treat self-links as directed

    for (auto& link : data.flowLinks) {
      link.flow /= data.sumWeightedDegree;
      if (link.source != link.target) {
        link.flow *= 2;
      }
    }
  }

  void calcDirdirFlow(FlowWorkspace& data, const Config& config) noexcept
  {
    data.method = config.flowModel == FlowModel::outdirdir ? "ingoing links only" : "undirected steady state, directed links";

    // Take one last power iteration
    const std::vector<double> nodeFlowSteadyState(data.nodeFlow);
    data.nodeFlow.assign(data.numNodes, 0.0);

    for (const auto& link : data.flowLinks) {
      data.nodeFlow[link.target] += nodeFlowSteadyState[link.source] * link.flow / data.sumLinkOutWeight[link.source];
    }

    double sumNodeFlow = std::accumulate(cbegin(data.nodeFlow), cend(data.nodeFlow), 0.0);

    // Update link data to represent flow instead of weight
    for (auto& link : data.flowLinks) {
      link.flow *= nodeFlowSteadyState[link.source] / data.sumLinkOutWeight[link.source] / sumNodeFlow;
    }
  }

  void calcRawdirFlow(FlowWorkspace& data) noexcept
  {
    data.method = "directed links with raw flow";
    data.notes.push_back(fmt::format(FMT_STRING("Total link weight {:g}"), data.sumLinkWeight));

    // Treat the link weights as flow (after global normalization) and
    // do one power iteration to set the node flow
    data.nodeFlow.assign(data.numNodes, 0.0);

    for (auto& link : data.flowLinks) {
      link.flow /= data.sumLinkWeight;
      data.nodeFlow[link.target] += link.flow;
    }
  }

  void usePrecomputedFlow(FlowWorkspace& data, const StateNetwork& network)
  {
    data.method = "precomputed directed flow";
    data.notes.push_back(fmt::format(FMT_STRING("Total link flow {:g}"), data.sumLinkWeight));

    if (network.haveFileInput()) {
      if (network.haveMemoryInput() && !network.haveStateNodeWeights()) {
        throw InfomapError(ExitCode::InputError, "Missing node flow in input data. Should be passed as a third field under a *States section.");
      }
      if (!network.haveMemoryInput() && !network.haveNodeWeights()) {
        throw InfomapError(ExitCode::InputError, "Missing node flow in input data. Should be passed as a third field under a *Vertices section.");
      }
    }

    // Treat the link weights as flow
    data.nodeFlow.assign(data.numNodes, 0.0);
    double sumFlow = 0.0;

    data.forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
      data.nodeFlow[nodeIndex] = node.weight;
      sumFlow += node.weight;
    });
    data.notes.push_back(fmt::format(FMT_STRING("Total node flow {:g}"), sumFlow));

    if (infomath::isEqual(sumFlow, 0)) {
      throw InfomapError(ExitCode::InputError, "Missing node flow. Set it on the node weight property.");
    }
    if (!infomath::isEqual(sumFlow, 1)) {
      if (infomath::isEqual(sumFlow, data.numNodes) && infomath::isEqual(data.nodeFlow[0], 1)) {
        Log() << "\n";
        Console::warn(0, "Node flow sums to the number of nodes; was node flow provided, or are default node weights being used? Normalizing.");
      } else {
        Log() << "\n";
        Console::warn(0, "Node flow sums to {:g}, normalizing.", sumFlow);
      }
      for (unsigned int i = 0; i < data.numNodes; ++i) {
        data.nodeFlow[i] /= sumFlow;
      }
    }
  }

} // namespace flow
} // namespace infomap
