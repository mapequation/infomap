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
#include "../config/Config.h"
#include "../utils/InfomapError.h"
#include "../utils/format.h"
#include <cstddef>
#include <vector>

namespace infomap {
namespace flow {

  namespace {

    void teleportToPrimaryNodes(FlowWorkspace& data, const StateNetwork& network, const Config& config)
    {
      if (config.teleportToNodes) {
        data.forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
          if (nodeIndex < data.bipartiteStartIndex)
            data.nodeTeleportWeights[nodeIndex] = node.weight;
        });
      } else if (config.recordedTeleportation) {
        // In proportion to the weight of the links from features to the node
        for (std::size_t k = data.bipartiteLinkStartIndex; k < data.flowLinks.size(); ++k) {
          data.nodeTeleportWeights[data.flowLinks[k].target] += data.flowLinks[k].flow;
        }
      } else {
        // In proportion to the weight of the links from the node
        for (std::size_t k = 0; k < data.bipartiteLinkStartIndex; ++k) {
          data.nodeTeleportWeights[data.flowLinks[k].source] += data.flowLinks[k].flow;
        }
      }
      normalize(data.nodeTeleportWeights);
    }

    // The two-step walk needs a step back: the option's second half sends flow from
    // the feature side to the primary side along explicit feature -> primary links.
    // A canonical bipartite file has none -- every link runs primary -> feature -- so
    // that half is a no-op and what comes out is not this flow model. It can
    // still look plausible: with --to-nodes, the flow is the uniform teleport distribution.
    void requireLinksFromFeatures(const FlowWorkspace& data)
    {
      if (data.bipartiteLinkStartIndex != data.flowLinks.size())
        return;
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("--bipartite-teleportation needs links from the feature side back to the "
                                                "primary side, and all {} links in this network run from the primary side "
                                                "to the feature side. Without them the second step of the two-step walk "
                                                "has nothing to follow and the resulting flow does not describe the "
                                                "network. Drop --bipartite-teleportation to use the two-step projection "
                                                "instead, which handles this input."),
                                     data.flowLinks.size()));
    }

    // The links from the primary nodes come first, and then those from the features. A step of the
    // walk is one of each, so that it starts and ends among the primary nodes.

    void addStepToFeatures(const FlowWorkspace& data, double beta, std::vector<double>& flow)
    {
      for (std::size_t k = 0; k < data.bipartiteLinkStartIndex; ++k) {
        const auto& link = data.flowLinks[k];
        flow[link.target] += beta * link.flow * flow[link.source];
      }
    }

    void addStepFromFeatures(const FlowWorkspace& data, const std::vector<double>& flow, std::vector<double>& next)
    {
      for (std::size_t k = data.bipartiteLinkStartIndex; k < data.flowLinks.size(); ++k) {
        const auto& link = data.flowLinks[k];
        next[link.target] += link.flow * flow[link.source];
      }
    }

    // The flow that reaches a feature without links back teleports, as from a dangling
    // primary node. The dangling rank does not cover it, as feature flow is 0 between iterations.
    void teleportFromDanglingFeatures(const FlowWorkspace& data, std::vector<double>& next)
    {
      double danglingFeatureFlow = 0.0;
      for (const auto i : data.danglingIndices) {
        if (i >= data.bipartiteStartIndex)
          danglingFeatureFlow += data.nodeFlow[i];
      }
      for (unsigned int i = 0; i < data.bipartiteStartIndex; ++i)
        next[i] += danglingFeatureFlow * data.nodeTeleportWeights[i];
    }

    void moveFeatureFlow(FlowWorkspace& data)
    {
      // A node that is not coded has no visit rate, and therefore no teleportation into it
      // either. The enter/exit flow rests on a node's self-teleportation teleFlow * weight
      // being part of its flow: without clearing both, the subtraction below zero leaves
      // the modules of feature nodes with negative enter flow.
      const auto uncode = [&data](unsigned int nodeIndex) {
        data.nodeFlow[nodeIndex] = 0.0;
        if (!data.nodeTeleportFlow.empty())
          data.nodeTeleportFlow[nodeIndex] = 0.0;
        if (!data.nodeTeleportWeights.empty())
          data.nodeTeleportWeights[nodeIndex] = 0.0;
      };

      // Every link is between an ordinary node and a feature node, which gives its flow to the other
      for (const auto& link : data.flowLinks) {
        const bool sourceIsFeature = link.source >= data.bipartiteStartIndex;
        data.nodeFlow[sourceIsFeature ? link.target : link.source] += link.flow;
        uncode(sourceIsFeature ? link.source : link.target); // Doesn't matter if done multiple times on each node.
      }

      // The teleportation that landed on the feature nodes lands on the coded nodes instead.
      // Otherwise the weights sum to less than 1, part of the recorded teleportation leaves
      // every module and enters none, and module enter and exit flow do not balance.
      normalize(data.nodeTeleportWeights);
    }

    // The regularized walk goes between the sides in each step also when it teleports, so the visits to
    // the ordinary nodes are half of all, and count twice when they are the only ones coded. The
    // teleportation stays as it is, as a feature node is passed on the way like for the links.
    void leaveOutFeatureVisits(FlowWorkspace& data)
    {
      std::fill(data.nodeFlow.begin() + data.bipartiteStartIndex, data.nodeFlow.end(), 0.0);
    }

  } // namespace

  void calcDirectedBipartiteFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config)
  {
    requireLinksFromFeatures(data);

    data.method = "directed bipartite links";
    data.describeTeleportation(config);
    teleportToPrimaryNodes(data, network, config);
    data.nodeFlow = data.nodeTeleportWeights;

    ListedLinks links { data.flowLinks };
    links.divideBySource(data.sumLinkOutWeight); // To step probabilities
    std::vector<double> lastFlow(data.numNodes, 0.0);
    double danglingRank = 0.0;
    data.convergence = iterateTeleportingFlow(config, data.nodeFlow, config.teleportationProbability, [&](unsigned int iter, double alpha, double beta) {
      danglingRank = data.startStep(alpha, beta, lastFlow);
      addStepToFeatures(data, beta, data.nodeFlow);
      teleportFromDanglingFeatures(data, lastFlow);
      addStepFromFeatures(data, data.nodeFlow, lastFlow);
      return data.advanceFlow(lastFlow, data.bipartiteStartIndex, iter, "ranks");
    });

    // Each iteration ends without flow on the features, but the links from them need it below
    const double beta = config.recordedTeleportation ? 1.0 - config.teleportationProbability : 1.0;
    addStepToFeatures(data, beta, lastFlow);

    double sumNodeRank = 1.0;
    if (!config.recordedTeleportation) {
      // Take one last step without teleportation. The flow that stops at a dangling node never
      // reaches the primary side, so the sum is less than 1 when there is one.
      sumNodeRank = flowOfLastStep(danglingRank);
      data.nodeFlow.assign(data.numNodes, 0.0);
      addStepFromFeatures(data, lastFlow, data.nodeFlow);
      normalize(data.nodeFlow);
    }

    // From step probability to flow. The flow of the features has the factor beta already.
    for (std::size_t k = 0; k < data.flowLinks.size(); ++k) {
      auto& link = data.flowLinks[k];
      const bool isFromPrimary = k < data.bipartiteLinkStartIndex;
      link.flow *= (isFromPrimary ? beta : 1.0) * lastFlow[link.source] / sumNodeRank;
    }
  }

  bool adjustBipartiteFlow(FlowWorkspace& data, const Config& config)
  {
    data.notes.push_back("Using bipartite links");

    const bool codeFeatures = config.skipAdjustBipartiteFlow || config.bipartiteTeleportation;
    if (!codeFeatures && data.teleportsToOtherSide)
      leaveOutFeatureVisits(data);
    else if (!codeFeatures)
      moveFeatureFlow(data);
    if (!codeFeatures || config.bipartiteTeleportation) {
      // Markov time 2 on the full network will correspond to markov time 1 between the real nodes.
      for (auto& link : data.flowLinks)
        link.flow *= 2;
      if (data.teleportsToOtherSide) {
        for (double& flow : data.nodeTeleportFlow)
          flow *= 2;
      }
    }
    return !codeFeatures;
  }

} // namespace flow
} // namespace infomap
