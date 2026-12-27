/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCalculator.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/format.h"
#include "../utils/infomath.h"
#include "../network/StateNetwork.h"
#include "../io/Config.h"
#include "../io/InfomapError.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>
#include <stdexcept>

namespace infomap {

using detail::normalize;

FlowCalculator::FlowCalculator(StateNetwork& network, const Config& config)
    : numNodes(network.numNodes())
{
  // Prepare data in sequence containers for fast access of individual elements
  nodeFlow.assign(numNodes, 0.0);
  nodeTeleportWeights.assign(numNodes, 0.0); // Fraction of teleportation flow landing on node i

  nodeOutDegree.assign(numNodes, 0);
  sumLinkOutWeight.assign(numNodes, 0.0);

  network.ensureFinalized(); // CSR is the consumed link store; build it if needed

  if (network.haveImplicitLinks()) {
    // Only the directed model's flow is worked out on the factored form. Every other
    // model reads the links one by one, so they are listed for it first.
    const bool relaxToSelf = config.isMultilayerNetwork() && config.multilayerRelaxToSelf;
    if (config.flowModel == FlowModel::directed && !config.regularized && !network.isBipartite() && !relaxToSelf) {
      calcDirectedImplicitFlow(network, config);
      finalize(network, config, false);
      return;
    }
    network.materializeImplicitLinks();
    network.ensureFinalized();
  }

  orderNodes(network, config);
  readLinks(network, config);
  findDanglingNodes(network, config);
  const bool normalizeNodeFlow = calcFlow(network, config);
  finalize(network, config, normalizeNodeFlow);
}

void FlowCalculator::orderNodes(const StateNetwork& network, const Config& config)
{
  nodeIndices.resize(numNodes);
  if (network.isBipartite() || config.flowModel != FlowModel::directed) {
    // Preserve node order
    std::iota(begin(nodeIndices), end(nodeIndices), 0);

    if (network.isBipartite()) {
      // The nodes are in id order, so the start index is the number of nodes with a
      // smaller id. Looking the start id up instead gave index 0 when no node has that
      // exact id, which made every node a feature node.
      const auto& nodes = network.nodes();
      bipartiteStartIndex = static_cast<unsigned int>(std::distance(nodes.begin(), nodes.lower_bound(network.bipartiteStartId())));
    }
  } else {
    // Store dangling nodes out-of-order,
    // with dangling nodes first to optimize calculation of dangling rank
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (network.isDangling(i)) ++nonDanglingStartIndex;
    }
    unsigned int nextDangling = 0;
    unsigned int nextNonDangling = nonDanglingStartIndex;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeIndices[i] = network.isDangling(i) ? nextDangling++ : nextNonDangling++;
    }
  }
}

void FlowCalculator::readLinks(StateNetwork& network, const Config& config)
{
  flowLinks.resize(network.numLinks(), { 0, 0, 0.0 });

  if (network.isBipartite()) {
    const auto bipartiteStartId = network.bipartiteStartId();

    for (unsigned int s = 0; s < numNodes; ++s) {
      const auto sourceIsFeature = network.nodeId(s) >= bipartiteStartId;
      if (sourceIsFeature) continue;
      bipartiteLinkStartIndex += network.outDegree(s);
    }
  }

  unsigned int linkIndex = 0;
  unsigned int featureLinkIndex = bipartiteLinkStartIndex; // bipartite case

  // The link-weight totals are summed here from the links this flow reads, per source
  // node first, so they agree with those links. The network's own totals are running
  // sums, which keep the rounding of every added and removed link: after remove_link
  // they can differ from the links held, and over tens of millions of fractional
  // weights they drift by about 1e-10.
  std::vector<double> linkWeightBySource(numNodes, 0.0);
  double sumSelfLinkWeight = 0.0;

  // CSR iterates links in (source, target) id order, identical to the nested
  // map, so flowLinks indices match. Translate CSR index -> FlowCalculator
  // internal index (the directed model reorders dangling nodes first).
  network.forEachLink([&](unsigned int srcIdx, unsigned int tgtIdx, double linkWeight, double) {
    const auto sourceId = network.nodeId(srcIdx);
    const auto targetId = network.nodeId(tgtIdx);
    const auto sourceIndex = nodeIndices[srcIdx];
    const auto targetIndex = nodeIndices[tgtIdx];

    // The parser checks this for the *Bipartite section only, so links from a *Links
    // section or the API reach here unchecked. A link inside one side breaks the flow
    // below, which takes every link to cross.
    if (network.isBipartite() && (sourceId >= network.bipartiteStartId()) == (targetId >= network.bipartiteStartId())) {
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("Link {} -> {} does not cross bipartite start id {}. In a bipartite network every "
                                                "link connects a node below the start id to a node at or above it."),
                                     sourceId,
                                     targetId,
                                     network.bipartiteStartId()));
    }

    ++nodeOutDegree[sourceIndex];
    sumLinkOutWeight[sourceIndex] += linkWeight;
    linkWeightBySource[sourceIndex] += linkWeight;
    nodeFlow[sourceIndex] += linkWeight;

    if (network.isBipartite() && sourceId >= network.bipartiteStartId()) {
      // Link from feature node to ordinary node
      flowLinks[featureLinkIndex].source = sourceIndex;
      flowLinks[featureLinkIndex].target = targetIndex;
      flowLinks[featureLinkIndex].flow = linkWeight;
      ++featureLinkIndex;
    } else {
      // Ordinary link, or unipartite
      flowLinks[linkIndex].source = sourceIndex;
      flowLinks[linkIndex].target = targetIndex;
      flowLinks[linkIndex].flow = linkWeight;
      ++linkIndex;
    }

    if (sourceIndex != targetIndex) {
      if (config.isUndirectedFlow()) {
        ++nodeOutDegree[targetIndex];
        sumLinkOutWeight[targetIndex] += linkWeight;
      }
      if (config.flowModel != FlowModel::outdirdir) {
        nodeFlow[targetIndex] += linkWeight;
      }
    } else {
      sumSelfLinkWeight += linkWeight;
    }
  });

  sumLinkWeight = std::accumulate(cbegin(linkWeightBySource), cend(linkWeightBySource), 0.0);
  // Self-links count once, as directed links.
  sumWeightedDegree = 2 * sumLinkWeight - sumSelfLinkWeight;
  normalize(nodeFlow, sumWeightedDegree);
}

void FlowCalculator::findDanglingNodes(const StateNetwork& network, const Config& config)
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

bool FlowCalculator::calcFlow(const StateNetwork& network, const Config& config)
{
  bool normalizeNodeFlow = false;

  switch (config.flowModel) {
  case FlowModel::undirected:
    if (config.regularized) {
      if (config.isMultilayerNetwork()) {
        calcUndirectedRegularizedMultilayerFlow(network, config);
      } else {
        calcUndirectedRegularizedFlow(network, config);
      }
    } else {
      calcUndirectedFlow();
    }
    break;
  case FlowModel::directed:
    if (network.isBipartite() && config.bipartiteTeleportation) {
      // The two-step walk needs a step back: the option's second half sends flow from
      // the feature side to the primary side along explicit feature -> primary links.
      // A canonical bipartite file has none -- every link runs primary -> feature -- so
      // that half is a no-op and what comes out is not this flow model. It can
      // still look plausible: with --to-nodes, the flow is the uniform teleport distribution.
      if (bipartiteLinkStartIndex == flowLinks.size()) {
        throw InfomapError(ExitCode::InputError,
                           fmt::format(FMT_STRING("--bipartite-teleportation needs links from the feature side back to the "
                                                  "primary side, and all {} links in this network run from the primary side "
                                                  "to the feature side. Without them the second step of the two-step walk "
                                                  "has nothing to follow and the resulting flow does not describe the "
                                                  "network. Drop --bipartite-teleportation to use the two-step projection "
                                                  "instead, which handles this input."),
                                       flowLinks.size()));
      }
      calcDirectedBipartiteFlow(network, config);
    } else {
      if (config.regularized) {
        if (config.isMultilayerNetwork()) {
          calcDirectedRegularizedMultilayerFlow(network, config);
        } else {
          calcDirectedRegularizedFlow(network, config);
        }
      } else if (config.isMultilayerNetwork() && config.multilayerRelaxToSelf) {
        calcDirectedRelaxToSelfFlow(network, config);
      } else {
        calcDirectedFlow(network, config);
      }
    }
    break;
  case FlowModel::undirdir:
  case FlowModel::outdirdir:
    calcDirdirFlow(config);
    normalizeNodeFlow = true;
    break;
  case FlowModel::rawdir:
    calcRawdirFlow();
    normalizeNodeFlow = true;
    break;
  case FlowModel::precomputed:
    usePrecomputedFlow(network, config);
    normalizeNodeFlow = true;
    break;
  }

  return normalizeNodeFlow;
}

void FlowCalculator::addFlowNote(const std::string& note)
{
  m_flowNotes.push_back(note);
}

void FlowCalculator::describeTeleportation(const Config& config)
{
  m_teleportation = fmt::format(FMT_STRING("{}, to {}"), config.recordedTeleportation ? "recorded" : "unrecorded", config.teleportToNodes ? "nodes" : "links");
}

void FlowCalculator::recordIteration(const detail::FlowIteration& iteration) noexcept
{
  m_haveIteration = true;
  m_iteration = iteration;
}

std::vector<unsigned int> FlowCalculator::physicalIds(const StateNetwork& network) const
{
  std::vector<unsigned int> physId(numNodes, 0);
  forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) { physId[nodeIndex] = node.physicalId; });
  return physId;
}

void FlowCalculator::teleportToNodeWeights(const StateNetwork& network)
{
  double sumNodeWeights = 0.0;

  forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
    nodeTeleportWeights[nodeIndex] = node.weight;
    sumNodeWeights += node.weight;
  });

  normalize(nodeTeleportWeights, sumNodeWeights);
}

double FlowCalculator::advanceFlow(const std::vector<double>& next, unsigned int numCodedNodes, unsigned int iteration, const char* name, double maxImbalance)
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

void FlowCalculator::calcUndirectedFlow() noexcept
{
  m_flowMethod = "undirected links";

  // Flow is outgoing transition probability times source node flow
  // = w_ij / s_ij * s_ij / sum(s_ij) = w_ij / sum(s_ij)
  // Count twice for non-loops to cover flow in both directions
  // Assuming convention to treat self-links as directed

  for (auto& link : flowLinks) {
    link.flow /= sumWeightedDegree;
    if (link.source != link.target) {
      link.flow *= 2;
    }
  }
}

void FlowCalculator::calcDirdirFlow(const Config& config) noexcept
{
  m_flowMethod = config.flowModel == FlowModel::outdirdir ? "ingoing links only" : "undirected steady state, directed links";

  // Take one last power iteration
  const std::vector<double> nodeFlowSteadyState(nodeFlow);
  nodeFlow.assign(numNodes, 0.0);

  for (const auto& link : flowLinks) {
    nodeFlow[link.target] += nodeFlowSteadyState[link.source] * link.flow / sumLinkOutWeight[link.source];
  }

  double sumNodeFlow = std::accumulate(cbegin(nodeFlow), cend(nodeFlow), 0.0);

  // Update link data to represent flow instead of weight
  for (auto& link : flowLinks) {
    link.flow *= nodeFlowSteadyState[link.source] / sumLinkOutWeight[link.source] / sumNodeFlow;
  }
}

void FlowCalculator::calcRawdirFlow() noexcept
{
  m_flowMethod = "directed links with raw flow";
  addFlowNote(fmt::format(FMT_STRING("Total link weight {:g}"), sumLinkWeight));

  // Treat the link weights as flow (after global normalization) and
  // do one power iteration to set the node flow
  nodeFlow.assign(numNodes, 0.0);

  for (auto& link : flowLinks) {
    link.flow /= sumLinkWeight;
    nodeFlow[link.target] += link.flow;
  }
}

void FlowCalculator::usePrecomputedFlow(const StateNetwork& network, const Config&)
{
  m_flowMethod = "precomputed directed flow";
  addFlowNote(fmt::format(FMT_STRING("Total link flow {:g}"), sumLinkWeight));

  if (network.haveFileInput()) {
    if (network.haveMemoryInput() && !network.haveStateNodeWeights()) {
      throw InfomapError(ExitCode::InputError, "Missing node flow in input data. Should be passed as a third field under a *States section.");
    }
    if (!network.haveMemoryInput() && !network.haveNodeWeights()) {
      throw InfomapError(ExitCode::InputError, "Missing node flow in input data. Should be passed as a third field under a *Vertices section.");
    }
  }

  // Treat the link weights as flow
  nodeFlow.assign(numNodes, 0.0);
  double sumFlow = 0.0;

  forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
    nodeFlow[nodeIndex] = node.weight;
    sumFlow += node.weight;
  });
  addFlowNote(fmt::format(FMT_STRING("Total node flow {:g}"), sumFlow));

  if (infomath::isEqual(sumFlow, 0)) {
    throw InfomapError(ExitCode::InputError, "Missing node flow. Set it on the node weight property.");
  }
  if (!infomath::isEqual(sumFlow, 1)) {
    if (infomath::isEqual(sumFlow, numNodes) && infomath::isEqual(nodeFlow[0], 1)) {
      Log() << "\n";
      Console::warn(0, "Node flow sums to the number of nodes; was node flow provided, or are default node weights being used? Normalizing.");
    } else {
      Log() << "\n";
      Console::warn(0, "Node flow sums to {:g}, normalizing.", sumFlow);
    }
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlow[i] /= sumFlow;
    }
  }
}

double FlowCalculator::accumulateDanglingRank() const noexcept
{
  // Two ways of locating the dangling nodes, one fast and one general. The directed
  // model orders them first, making their flow a prefix; bipartite input cannot use
  // that ordering, so their positions were collected explicitly. An empty list means
  // the prefix form applies -- including the case of no dangling nodes at all, where
  // both forms sum to zero.
  if (danglingIndices.empty()) {
    return std::accumulate(cbegin(nodeFlow), cbegin(nodeFlow) + nonDanglingStartIndex, 0.0);
  }

  double sum = 0.0;
  for (const auto i : danglingIndices) {
    sum += nodeFlow[i];
  }
  return sum;
}

} // namespace infomap
