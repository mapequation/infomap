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
#include "../network/StateNetwork.h"
#include "../config/Config.h"
#include <algorithm>
#include <numeric>

namespace infomap {
namespace flow {

  namespace {

    // For links listed one by one or kept in factored form
    template <typename Links>
    void calcFlowAlong(FlowWorkspace& data, const StateNetwork& network, const Config& config, Links links) noexcept
    {
      data.method = "directed links";
      data.describeTeleportation(config);

      // Calculate the teleport rate distribution
      if (config.teleportToNodes) {
        data.teleportToNodeWeights(network);
      } else {
        // Teleport to links

        // Teleport proportionally to out-degree, or in-degree if recorded teleportation.
        // Normalized by their own sum, so the weights sum to 1 to rounding. The power
        // iteration rescales the flow whenever its total drifts from 1, and weights that
        // sum to 1 - 1e-10 make it cycle there instead of converging.
        links.addValues(data.nodeTeleportWeights, config.recordedTeleportation);
        normalize(data.nodeTeleportWeights);
      }

      // Normalize link weights with respect to its source nodes total out-link weight;
      links.divideBySource(data.sumLinkOutWeight);
      auto addStep = links.stepper(data.numNodes);

      std::vector<double> nodeFlowTmp(data.numNodes, 0.0);
      double danglingRank = 0.0;

      // Calculate PageRank
      const auto iteration = [&](unsigned int iter, const double alpha, const double beta) {
        danglingRank = data.accumulateDanglingRank();

        // Flow from teleportation
        const auto teleportationFlow = alpha + beta * danglingRank;
        std::transform(data.nodeTeleportWeights.begin(), data.nodeTeleportWeights.end(), nodeFlowTmp.begin(), [&](double weight) { return teleportationFlow * weight; });

        // Flow from links
        addStep(data.nodeFlow, beta, nodeFlowTmp);

        return data.advanceFlow(nodeFlowTmp, data.numNodes, iter, "flow");
      };

      const auto result = iterateTeleportingFlow(config, data.nodeFlow, config.teleportationProbability, iteration);
      data.convergence = result;

      double sumNodeRank = 1.0;
      double beta = 1.0 - config.teleportationProbability;

      if (!config.recordedTeleportation) {
        // Take one last power iteration excluding the teleportation
        // and normalize node flow
        sumNodeRank = 1.0 - danglingRank;
        data.nodeFlow.assign(data.numNodes, 0.0);

        links.addStepDividedBy(nodeFlowTmp, sumNodeRank, data.nodeFlow);

        beta = 1.0;
      }

      // Update the links with their global flow from the PageRank values.
      // Note: beta is set to 1 if unrecorded teleportation
      links.multiplyBySource(nodeFlowTmp, beta, sumNodeRank);
    }

  } // namespace

  void calcDirectedFlow(FlowWorkspace& data, const StateNetwork& network, const Config& config) noexcept
  {
    calcFlowAlong(data, network, config, ListedLinks { data.flowLinks });
  }

  void calcDirectedImplicitFlow(FlowWorkspace& data, StateNetwork& network, const Config& config)
  {
    auto& links = network.implicitLinksToScale();

    // No link list needs the dangling nodes first here, so the nodes keep the network's order
    data.nodeIndices.resize(data.numNodes);
    std::iota(begin(data.nodeIndices), end(data.nodeIndices), 0);

    // The two values of each state node start as its scales, which give the weights of its
    // links, and end as its flow scales
    links.intraFlowScale = links.intraScale;
    links.relaxFlowScale = links.relaxScale;
    const FactoredLinks factoredLinks { links, links.intraFlowScale, links.relaxFlowScale };

    // The link-weight totals are summed from the links, per source node first, as for links
    // listed one by one. The flow starts from each node's share of the weighted degree,
    // with a self-link counted once.
    double sumSelfLinkWeight = 0.0;
    factoredLinks.addValues(data.nodeFlow, true);
    for (unsigned int s = 0; s < data.numNodes; ++s) {
      data.nodeOutDegree[s] = links.outDegree(s);
      if (data.nodeOutDegree[s] == 0) {
        data.danglingIndices.push_back(s);
      }
      data.sumLinkOutWeight[s] = links.outWeight(s);
      const double selfLinkWeight = links.selfLinkWeight(s);
      sumSelfLinkWeight += selfLinkWeight;
      data.nodeFlow[s] += data.sumLinkOutWeight[s] - selfLinkWeight;
    }
    data.sumLinkWeight = std::accumulate(cbegin(data.sumLinkOutWeight), cend(data.sumLinkOutWeight), 0.0);
    data.sumWeightedDegree = 2 * data.sumLinkWeight - sumSelfLinkWeight;
    normalize(data.nodeFlow, data.sumWeightedDegree);

    calcFlowAlong(data, network, config, factoredLinks);

    // What each node sends and receives along its links, which finalize() has no list of
    data.implicitLinkExitFlow.assign(data.numNodes, 0.0);
    data.implicitLinkEnterFlow.assign(data.numNodes, 0.0);
    for (unsigned int s = 0; s < data.numNodes; ++s) {
      data.implicitLinkExitFlow[s] = links.outFlow(s);
    }
    factoredLinks.addValues(data.implicitLinkEnterFlow, true);
  }

} // namespace flow
} // namespace infomap
