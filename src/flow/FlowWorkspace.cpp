/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowWorkspace.h"
#include "../config/Config.h"
#include "../utils/Console.h"
#include "../utils/InfomapError.h"
#include "../utils/format.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>
#include <stdexcept>

namespace infomap {
namespace flow {

  namespace {

    // Gives the dangling nodes the first positions, to optimize the calculation of the dangling
    // rank. Returns the number of them.
    unsigned int orderDanglingFirst(const StateNetwork& network, std::vector<unsigned int>& nodeIndices)
    {
      const auto numNodes = static_cast<unsigned int>(nodeIndices.size());
      unsigned int numDangling = 0;
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (network.isDangling(i))
          ++numDangling;
      }
      unsigned int nextDangling = 0;
      unsigned int nextNonDangling = numDangling;
      for (unsigned int i = 0; i < numNodes; ++i)
        nodeIndices[i] = network.isDangling(i) ? nextDangling++ : nextNonDangling++;
      return numDangling;
    }

    // Of a bipartite network
    bool isFeature(const StateNetwork& network, unsigned int node)
    {
      return network.nodeId(node) >= network.bipartiteStartId();
    }

    // The nodes are in id order, so the index of the first feature is the number of nodes with a
    // smaller id. Looking the start id up instead gave index 0 when no node has that
    // exact id, which made every node a feature node.
    unsigned int firstFeatureIndex(const StateNetwork& network)
    {
      const auto& nodes = network.nodes();
      return static_cast<unsigned int>(std::distance(nodes.begin(), nodes.lower_bound(network.bipartiteStartId())));
    }

    unsigned int countLinksFromPrimaryNodes(const StateNetwork& network)
    {
      unsigned int numLinks = 0;
      for (unsigned int node = 0; node < network.numNodes(); ++node) {
        if (!isFeature(network, node))
          numLinks += network.outDegree(node);
      }
      return numLinks;
    }

    // The parser checks this for the *Bipartite section only, so links from a *Links
    // section or the API are unchecked. A link inside one side breaks the flow
    // models, which take every link to cross.
    [[noreturn]] void refuseLinkWithinSide(const StateNetwork& network, unsigned int source, unsigned int target)
    {
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("Link {} -> {} does not cross bipartite start id {}. In a bipartite network every "
                                                "link connects a node below the start id to a node at or above it."),
                                     network.nodeId(source),
                                     network.nodeId(target),
                                     network.bipartiteStartId()));
    }

  } // namespace

  FlowWorkspace::FlowWorkspace(const StateNetwork& network)
      : numNodes(network.numNodes()),
        nodeFlow(numNodes, 0.0),
        nodeTeleportWeights(numNodes, 0.0),
        sumLinkOutWeight(numNodes, 0.0),
        nodeOutDegree(numNodes, 0)
  {
  }

  void FlowWorkspace::readLinks(const StateNetwork& network, const Config& config)
  {
    orderNodes(network, config);
    addLinks(network, config);
    findDanglingNodes(network, config);
  }

  void FlowWorkspace::orderNodes(const StateNetwork& network, const Config& config)
  {
    nodeIndices.resize(numNodes);
    if (config.flowModel == FlowModel::directed && !network.isBipartite())
      nonDanglingStartIndex = orderDanglingFirst(network, nodeIndices);
    else
      std::iota(begin(nodeIndices), end(nodeIndices), 0); // That of the network

    if (network.isBipartite())
      bipartiteStartIndex = firstFeatureIndex(network);
  }

  void FlowWorkspace::addLinks(const StateNetwork& network, const Config& config)
  {
    const bool isBipartite = network.isBipartite();
    if (isBipartite)
      bipartiteLinkStartIndex = countLinksFromPrimaryNodes(network);
    flowLinks.resize(network.numLinks(), { 0, 0, 0.0 });
    unsigned int linkIndex = 0;
    unsigned int featureLinkIndex = bipartiteLinkStartIndex;

    // The link-weight totals are summed here from the links this flow reads, per source
    // node first, so they agree with those links. The network's own totals are running
    // sums, which keep the rounding of every added and removed link: after remove_link
    // they can differ from the links held, and over tens of millions of fractional
    // weights they drift by about 1e-10.
    std::vector<double> linkWeightBySource(numNodes, 0.0);
    double sumSelfLinkWeight = 0.0;
    network.forEachLink([&](unsigned int source, unsigned int target, double linkWeight) {
      const bool isFromFeature = isBipartite && isFeature(network, source);
      if (isBipartite && isFromFeature == isFeature(network, target))
        refuseLinkWithinSide(network, source, target);

      const auto sourceIndex = nodeIndices[source];
      const auto targetIndex = nodeIndices[target];
      flowLinks[isFromFeature ? featureLinkIndex++ : linkIndex++] = { sourceIndex, targetIndex, linkWeight };
      ++nodeOutDegree[sourceIndex];
      sumLinkOutWeight[sourceIndex] += linkWeight;
      linkWeightBySource[sourceIndex] += linkWeight;
      nodeFlow[sourceIndex] += linkWeight;
      if (sourceIndex == targetIndex) {
        sumSelfLinkWeight += linkWeight;
        return;
      }
      if (config.isUndirectedFlow()) {
        ++nodeOutDegree[targetIndex];
        sumLinkOutWeight[targetIndex] += linkWeight;
      }
      if (config.flowModel != FlowModel::outdirdir)
        nodeFlow[targetIndex] += linkWeight;
    });

    sumLinkWeight = std::accumulate(cbegin(linkWeightBySource), cend(linkWeightBySource), 0.0);
    // Self-links count once, as directed links.
    sumWeightedDegree = 2 * sumLinkWeight - sumSelfLinkWeight;
    normalize(nodeFlow, sumWeightedDegree);
  }

  void FlowWorkspace::findDanglingNodes(const StateNetwork& network, const Config& config)
  {
    // The directed model normally finds the dangling nodes as a prefix of nodeFlow,
    // having ordered them first above. Bipartite input keeps the network's node order,
    // since the feature side is identified by an index range, so nonDanglingStartIndex
    // stays 0 and their positions have to be collected here instead -- out-degree is
    // only known now that the links have been counted.
    if (network.isBipartite() && config.flowModel == FlowModel::directed) {
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (nodeOutDegree[i] == 0) {
          danglingIndices.push_back(i);
        }
      }
    }
  }

  std::vector<unsigned int> FlowWorkspace::physicalIds(const StateNetwork& network) const
  {
    std::vector<unsigned int> physId(numNodes, 0);
    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) { physId[nodeIndex] = node.physicalId; });
    return physId;
  }

  void FlowWorkspace::teleportToNodeWeights(const StateNetwork& network)
  {
    double sumNodeWeights = 0.0;

    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
      nodeTeleportWeights[nodeIndex] = node.weight;
      sumNodeWeights += node.weight;
    });

    normalize(nodeTeleportWeights, sumNodeWeights);
  }

  void FlowWorkspace::describeTeleportation(const Config& config)
  {
    teleportation = fmt::format(FMT_STRING("{}, to {}"), config.recordedTeleportation ? "recorded" : "unrecorded", config.teleportToNodes ? "nodes" : "links");
  }

  double FlowWorkspace::startStep(double alpha, double beta, std::vector<double>& next) const
  {
    const double danglingRank = accumulateDanglingRank();
    const double teleportationFlow = alpha + beta * danglingRank;
    std::transform(nodeTeleportWeights.begin(), nodeTeleportWeights.end(), next.begin(), [&](double weight) { return teleportationFlow * weight; });
    return danglingRank;
  }

  double FlowWorkspace::advanceFlow(const std::vector<double>& next, unsigned int numCodedNodes, unsigned int iteration, const char* name, double maxImbalance)
  {
    double nodeFlowDiff = -1.0; // Start with -1.0 so we don't have to subtract it later
    double error = 0.0;
    for (unsigned int i = 0; i < numCodedNodes; ++i) {
      nodeFlowDiff += next[i];
      error += std::abs(next[i] - nodeFlow[i]);
    }

    nodeFlow = next;

    // Normalize if needed
    if (std::abs(nodeFlowDiff) > 1.0e-10) {
      Console::detail(1, "normalizing {} after {} power iterations with error {:g}", name, iteration, nodeFlowDiff);
      if (std::abs(nodeFlowDiff) > maxImbalance) {
        throw std::runtime_error(fmt::format(FMT_STRING("Total flow differs from 1 by {} after {} iterations. Please report the issue.\n"), nodeFlowDiff, iteration));
      }
      normalize(nodeFlow, nodeFlowDiff + 1.0);
    }

    return error;
  }

  double FlowWorkspace::accumulateDanglingRank() const noexcept
  {
    // Two ways of locating the dangling nodes, one fast and one general. The directed
    // model orders them first, making their flow a prefix; bipartite input cannot use
    // that ordering, so their positions were collected explicitly. An empty list means
    // the prefix form applies -- including the case of no dangling nodes at all, where
    // both forms sum to zero.
    if (danglingIndices.empty()) {
      return std::accumulate(cbegin(nodeFlow), cbegin(nodeFlow) + nonDanglingStartIndex, 0.0);
    }

    return std::accumulate(cbegin(danglingIndices), cend(danglingIndices), 0.0, [this](double sum, unsigned int i) { return sum + nodeFlow[i]; });
  }

} // namespace flow
} // namespace infomap
