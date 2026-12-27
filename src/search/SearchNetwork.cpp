/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "SearchLog.h"
#include "../network/Network.h"
#include "../utils/Console.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace infomap {

namespace {
  // The position of each child of a module, by address: an open-addressing hash table that
  // is at most half full.
  class NodeIndexTable {
  public:
    // An enumerator, as an odr-used static constexpr member needs a definition in C++14
    enum : unsigned int { notFound = std::numeric_limits<unsigned int>::max() };

    explicit NodeIndexTable(const InfoNode& parent)
    {
      std::size_t capacity = 4;
      while (capacity < 2 * static_cast<std::size_t>(parent.childDegree())) {
        capacity *= 2;
        --m_shift;
      }
      m_slots.resize(capacity, { nullptr, 0 });
      unsigned int index = 0;
      for (const InfoNode& node : parent) {
        std::size_t slot = firstSlot(&node);
        while (m_slots[slot].node != nullptr)
          slot = (slot + 1) & (m_slots.size() - 1);
        m_slots[slot] = { &node, index++ };
      }
    }

    unsigned int find(const InfoNode* node) const
    {
      for (std::size_t slot = firstSlot(node);; slot = (slot + 1) & (m_slots.size() - 1)) {
        if (m_slots[slot].node == node)
          return m_slots[slot].index;
        if (m_slots[slot].node == nullptr)
          return notFound;
      }
    }

  private:
    struct Slot {
      const InfoNode* node;
      unsigned int index;
    };

    // The top bits of a multiplicative hash; capacity 4 takes the top 2.
    std::size_t firstSlot(const InfoNode* node) const
    {
      return static_cast<std::size_t>((static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(node)) * 0x9E3779B97F4A7C15ull) >> m_shift);
    }

    unsigned int m_shift = 62;
    std::vector<Slot> m_slots;
  };
} // namespace

void PartitionSearch::initNetwork(Network& network)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  // A fresh network init invalidates any previous hard partition restore buffer.
  m_originalLeafNodes.clear();
  if (m_root.firstChild != nullptr || m_root.collapsedFirstChild() != nullptr) {
    m_root.deleteChildren();
    m_leafNodes.clear();
  }
  generateSubNetwork(network);

  initOptimizer();

  // Per-instance network properties for entropy bias correction must be set after the
  // optimizer/objective exists and before init() reads them via calcCodelength().
  if (m_config.entropyBiasCorrection)
    objective().setNetworkProperties(network);

  initEnterExitFlow();
  init();
}

void PartitionSearch::initNetwork(InfoNode& parent, bool asSuperNetwork, bool onlyLinkedNodes)
{
  m_originalLeafNodes.clear();
  generateSubNetwork(parent, onlyLinkedNodes);

  if (asSuperNetwork)
    transformNodeFlowToEnterFlow(m_root);

  // Before init() prices the one-level codelength with it.
  objective().setNumNodes(numLeafNodes());

  init();
}

void PartitionSearch::generateSubNetwork(Network& network)
{
  unsigned int numNodes = network.numNodes();
  auto& metaData = network.metaData();
  m_config.numMetaDataDimensions = network.numMetaDataColumns();

  Console::detail(1, "build internal network with {} nodes and {} links", numNodes, network.numLinks());
  if (!metaData.empty()) {
    Console::detail(1, "with {} meta-data records in {} dimensions", metaData.size(), m_config.numMetaDataDimensions);
  }

  // With the links in factored form, the leaf nodes get their edges from it when asked
  // instead of storing one for every link it stands for. What rescales single edges or
  // reads the stored ones from several threads keeps the stored edges.
  m_virtualLeafEdges = nullptr;
  m_ownVirtualLeafEdges.reset();
  bool useVirtualLeafEdges = network.haveImplicitLinks() && !m_config.variableMarkovTime && !m_config.innerParallelization && VirtualLeafEdges::supports(network);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // The lossy map equation reads the stored edges of the leaf nodes
  if (m_config.lossy)
    useVirtualLeafEdges = false;
#endif

  m_leafNodes.reserve(numNodes);
  m_nodePool.reserve(numNodes);
  double sumNodeFlow = 0.0;
  double sumTeleFlow = 0.0;

  // Every per-layer teleport term the objective adds is a teleport flow times a teleport
  // weight, or a difference of two such flows, so a network where nothing teleports
  // contributes nothing at all. Skipping the data there costs one scan and saves an
  // InfoNodeExtras per leaf node plus a per-module map lookup on every move. It is all
  // or nothing: a node that does not teleport still pays the flow its module teleports
  // away, so its own zero is not enough to leave it out.
  bool haveLayerTeleportFlow = false;
  if (m_config.isRegularizedMultilayerFlow()) {
    for (auto& nodeIt : network.nodes()) {
      if (nodeIt.second.teleportsWithinLayer && nodeIt.second.teleFlow > 0) {
        haveLayerTeleportFlow = true;
        break;
      }
    }
  }

  m_leafNodes.reserve(network.numNodes());
  for (auto& nodeIt : network.nodes()) {
    auto& networkNode = nodeIt.second;
    const double teleportFlow = networkNode.teleportsWithinLayer ? 0.0 : networkNode.teleFlow;
    auto* node = &allocNode(networkNode.flow, networkNode.id, networkNode.physicalId, networkNode.layerId);
    node->data.teleportWeight = networkNode.teleportWeight;
    node->data.teleportFlow = teleportFlow;
    node->data.exitFlow = networkNode.exitFlow;
    node->data.enterFlow = networkNode.enterFlow;
    // The tree drops self-links below, so a node whose only out-link is a self-link has
    // no out-edges there, but the flow calculation did not take it for dangling.
    // Keep the network's classification for initEnterExitFlow.
    node->dangling = network.isDangling(network.indexOfId(networkNode.id));
    // Only regularized-multilayer flow consumes layerTeleFlowData; populating it
    // unconditionally would allocate an InfoNodeExtras for every node and defeat
    // the out-of-line shrink (extras must stay null in the common case).
    if (haveLayerTeleportFlow)
      node->ensureExtras().layerTeleFlowData.emplace_back(networkNode.layerId, networkNode.teleFlow, networkNode.teleportWeight);
    if (m_config.haveMetaData()) {
      auto meta = metaData.find(networkNode.id);
      if (meta != metaData.end()) {
        node->ensureExtras().metaData = meta->second;
      } else {
        node->ensureExtras().metaData = std::vector<int>(m_config.numMetaDataDimensions, -1);
      }
    }
    sumNodeFlow += networkNode.flow;
    sumTeleFlow += teleportFlow;
    m_root.addChild(node);
    m_leafNodes.push_back(node);
  }
  m_root.data.flow = sumNodeFlow;
  m_root.data.teleportFlow = sumTeleFlow;
  m_networkHasLinks = network.numLinks() != 0;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);

  bool changeMarkovTime = std::abs(m_config.markovTime - 1) > 1e-3;
  if (changeMarkovTime) {
    Console::detail(1, "rescale link flow with global Markov time {:g}", m_config.markovTime);
  }

  if (m_config.variableMarkovTime) {
    Console::detail(1, "rescale link flow with variable Markov time");
    if (std::abs(m_config.variableMarkovTimeDamping - 1) > 1e-9) {
      Console::detail(1, "use variable Markov time strength {:g}", m_config.variableMarkovTimeDamping);
    }
  }

  // Self-links are left out of the optimization: they don't change enter/exit flow on modular level
  std::vector<unsigned int> outDegree(numNodes, 0);
  std::vector<unsigned int> inDegree(numNodes, 0);
  std::vector<double> entropies(numNodes, 0);
  {
    std::vector<double> sumWeight(numNodes, 0);
    network.forEachLink([&](unsigned int sourceIndex, unsigned int targetIndex, double weight, double) {
      if (sourceIndex == targetIndex)
        return;
      ++outDegree[sourceIndex];
      ++inDegree[targetIndex];
      const double weightEntropy = infomath::plogp(weight);
      entropies[sourceIndex] -= weightEntropy;
      sumWeight[sourceIndex] += weight;
      if (m_config.isUndirectedFlow()) {
        entropies[targetIndex] -= weightEntropy;
        sumWeight[targetIndex] += weight;
      }
    });
    for (unsigned int i = 0; i < numNodes; ++i)
      entropies[i] = sumWeight[i] > 1e-9 ? (entropies[i] + infomath::plogp(sumWeight[i])) / sumWeight[i] : 0;
  }

  if (!useVirtualLeafEdges)
    m_leafEdges.reset(new InfoEdge[std::accumulate(outDegree.begin(), outDegree.end(), std::accumulate(inDegree.begin(), inDegree.end(), std::size_t { 0 }))]);
  InfoEdge* nextEdges = m_leafEdges.get();

  double maxEntropy = 0.0;
  double maxFlow = 0.0;
  double entropyRate = 0.0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    InfoNode& node = *m_leafNodes[i];
    if (!useVirtualLeafEdges)
      nextEdges = node.useEdgeBlock(nextEdges, outDegree[i], inDegree[i]);
    maxEntropy = std::max(maxEntropy, entropies[i]);
    entropyRate += node.data.flow * entropies[i];
    maxFlow = std::max(maxFlow, node.data.flow);
  }

  m_entropyRate = entropyRate;
  m_maxEntropy = maxEntropy;
  m_maxFlow = maxFlow;

  double minLocalScale = m_config.variableMarkovTimeMinLocalScale;
  double damping = m_config.variableMarkovTimeDamping;

  // An undirected run reads a link a b and its opposite link b a as one link
  double totDegree = network.sumDegree();

  // The Markov time scale of each link is maxScale over a local scale. Empty without
  // variable Markov time, and without links, where there is nothing to rescale and
  // maxFlow * totDegree = 0 would give linlog(0) = log2(0).
  double maxScale = 0.0;
  std::vector<double> localScale;
  if (m_config.variableMarkovTime && totDegree > 0) {
    // maxFlow * totDegree is the largest effective degree. With the walk's own flow it is at
    // least 1, but node weights as flow or the teleportation flow under --regularized can put
    // it below, and its log would scale the links by a negative Markov time.
    maxScale = infomath::linlog(std::max(1.0, maxFlow * totDegree), damping);
    if (damping < 0) {
      maxScale = infomath::linlog(pow(2.0, maxEntropy), -damping);
    }
    // Each link divides by a local scale floored at minLocalScale, so floor the largest one
    // there too. Otherwise, when the largest effective degree is below 2 (the default
    // minLocalScale, log2(2)), every link was scaled by less than 1, and by 0 at degree 1: two
    // disjoint links reported 0 bits, and node weights as flow left a walk without steps.
    maxScale = std::max(minLocalScale, maxScale);
    localScale.reserve(numNodes);
    for (unsigned int i = 0; i < numNodes; ++i)
      localScale.push_back(damping < 0 ? infomath::linlog(pow(2.0, entropies[i]), -damping) : infomath::linlog(std::max(minLocalScale, m_leafNodes[i]->data.flow * totDegree), damping));
  }

  if (useVirtualLeafEdges) {
    Console::detail(1, "reading the links between state nodes from their factored form");
    m_ownVirtualLeafEdges = std::make_unique<VirtualLeafEdges>(network.sharedImplicitLinks(), m_leafNodes, m_config.markovTime);
    m_virtualLeafEdges = m_ownVirtualLeafEdges.get();
    return;
  }

  // The scaled flow stays on the tree's edges and is not written back to the network, which
  // the workers of --parallel-trials share and getLinks(flow=True) reads.
  network.forEachLink([&](unsigned int sourceIndex, unsigned int targetIndex, double, double flow) {
    if (sourceIndex == targetIndex)
      return;
    double linkFlow = flow * m_config.markovTime;
    if (!localScale.empty()) {
      // Under undirected flow a link takes the larger scale of its two ends. Keep it per link,
      // so the scale does not depend on the links listed before it.
      const double linkLocalScale = m_config.isUndirectedFlow() ? std::max(localScale[sourceIndex], localScale[targetIndex]) : localScale[sourceIndex];
      linkFlow *= maxScale / std::max(minLocalScale, linkLocalScale);
    }
    m_leafNodes[sourceIndex]->addOutEdge(*m_leafNodes[targetIndex], linkFlow);
  });
}

void PartitionSearch::generateSubNetwork(InfoNode& parent, bool onlyLinkedNodes)
{
  // Store parent module
  m_root.owner = &parent;
  m_root.data = parent.data;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  m_root.lossyEntropy = parent.lossyEntropy;
  m_root.lossyFlowLogFlow = parent.lossyFlowLogFlow;
#endif

  // The place of each child among the cloned nodes, when the children without links are
  // left out. All children are cloned otherwise, in their own order.
  std::vector<unsigned int> cloneIndices;
  unsigned int numNodes = parent.childDegree();
  if (onlyLinkedNodes) {
    cloneIndices.reserve(numNodes);
    numNodes = 0;
    for (const InfoNode& node : parent) {
      if (degree(node) == 0)
        cloneIndices.push_back(NodeIndexTable::notFound);
      else
        cloneIndices.push_back(numNodes++);
    }
  }
  const bool leavesOutNodes = !cloneIndices.empty();
  m_leafNodes.resize(numNodes);
  // Reserve the pool to the exact clone count. The ramp slack is small, but the
  // recursive phase keeps many sub-searches alive at once and the summed slack
  // dominates the pool RSS overhead on higher-order networks; an exact first
  // chunk removes it. Module nodes allocated later still ramp from
  // kInitialChunk, which stays tight for the tiny refined modules.
  m_nodePool.reserve(numNodes);

  // Decide whether a link stays inside the module from the module's own node
  // list, never from the neighbour's parent pointer. In the recursive partition,
  // the task that owns a neighbouring module reparents its nodes while this one
  // runs, so reading the neighbour's parent would be a data race.
  const NodeIndexTable ownNodes(parent);

  // The index of each out-link's target in this module, in iteration order, so each
  // link is looked up once.
  std::vector<unsigned int> targetIndices;
  std::vector<unsigned int> outDegree(numNodes, 0);
  std::vector<unsigned int> inDegree(numNodes, 0);
  unsigned int childIndex = 0;
  EdgeScratch edgeScratch;
  for (InfoNode& node : parent) {
    const unsigned int sourceIndex = leavesOutNodes ? cloneIndices[childIndex] : childIndex;
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      unsigned int targetIndex = ownNodes.find(edge.neighbour);
      if (leavesOutNodes && targetIndex != NodeIndexTable::notFound)
        targetIndex = cloneIndices[targetIndex];
      targetIndices.push_back(targetIndex);
      if (targetIndex != NodeIndexTable::notFound) {
        ++outDegree[sourceIndex];
        ++inDegree[targetIndex];
      }
    }
    ++childIndex;
  }

  Console::detail(1, "generate sub network with {} nodes", numNodes);

  m_leafEdges.reset(new InfoEdge[std::accumulate(outDegree.begin(), outDegree.end(), std::accumulate(inDegree.begin(), inDegree.end(), std::size_t { 0 }))]);
  InfoEdge* nextEdges = m_leafEdges.get();

  childIndex = 0;
  for (InfoNode& node : parent) {
    node.index = childIndex;
    const unsigned int cloneIndex = leavesOutNodes ? cloneIndices[childIndex] : childIndex;
    ++childIndex;
    if (cloneIndex == NodeIndexTable::notFound)
      continue;
    auto* clonedNode = &allocNode(node);
    clonedNode->initClean();
    nextEdges = clonedNode->useEdgeBlock(nextEdges, outDegree[cloneIndex], inDegree[cloneIndex]);
    m_root.addChild(clonedNode);
    m_leafNodes[cloneIndex] = clonedNode;
  }

  // Clone the links inside the module
  auto targetIndex = targetIndices.cbegin();
  childIndex = 0;
  for (InfoNode& node : parent) {
    const unsigned int sourceIndex = leavesOutNodes ? cloneIndices[childIndex] : childIndex;
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      if (*targetIndex != NodeIndexTable::notFound)
        m_leafNodes[sourceIndex]->addOutEdge(*m_leafNodes[*targetIndex], edge.flow);
      ++targetIndex;
    }
    ++childIndex;
  }
}

void PartitionSearch::init()
{
  initObjectiveForNetwork();

  // The one-module partition's codelength, not the bare root's. They differ by any
  // partition-level term the objective charges, and the collapse below installs this
  // value verbatim on a tree that does have one module -- so a reference without the
  // term made `Relative savings` compare two different objectives, and made a
  // collapsed run report a number its own tree does not evaluate to. No
  // effect unless such a term is configured: with --preferred-number-of-modules
  // unset the cost is identically zero.
  m_oneLevelCodelength = calcCodelength(m_root) + calcTreeCodelengthCost(1);
  Console::detail(1, "one-level codelength: {}", logText(m_oneLevelCodelength));
}

void PartitionSearch::initEnterExitFlow()
{
  // Not done in Bayesian
  // TODO: Skip this, always add enter/exit/tele flow from flow calculator
  // Calculate enter/exit
  double alpha = m_config.teleportationProbability;
  double beta = 1.0 - alpha;
  EdgeScratch edgeScratch;

  for (auto* n : m_leafNodes) {
    n->data.enterFlow = n->data.exitFlow = 0.0;
  }
  // Under --regularized the flow calculator sets each node's teleportation flow and weight,
  // and the enter and exit flow are its links plus the teleportation to and from other nodes,
  // as the module terms in aggregateFlowValuesFromLeafToRoot() and the optimizer price them.
  // Taking them from the node flow instead, less self-teleportation, agrees with that only
  // when the node flow is the walk's own. With node weights as flow, a Markov time other than
  // 1 or variable Markov time it is not, and modules got negative enter flow, exit
  // flow the walk does not have, and a restored tree a different codelength than the
  // search gave it.
  if (m_config.usesRegularizedFlow()) {
    const double sumTeleportFlow = m_root.data.teleportFlow;
    const bool undirectedLinks = m_config.isUndirectedClustering();
    // Regularized multilayer flow teleports within a layer, so a node's teleportation
    // enter flow comes from the other nodes in its layer.
    std::map<unsigned int, double> layerTeleportFlow;
    for (const auto* n : m_leafNodes) {
      for (const auto& layerData : n->layerTeleFlowData())
        layerTeleportFlow[layerData.layerId] += layerData.teleportFlow;
    }
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
        if (undirectedLinks) {
          double halfFlow = edge.flow / 2;
          node.data.exitFlow += halfFlow;
          edge.neighbour->data.exitFlow += halfFlow;
          node.data.enterFlow += halfFlow;
          edge.neighbour->data.enterFlow += halfFlow;
        } else {
          node.data.exitFlow += edge.flow;
          edge.neighbour->data.enterFlow += edge.flow;
        }
      }
      node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
      node.data.enterFlow += (sumTeleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
      for (const auto& layerData : node.layerTeleFlowData()) {
        node.data.exitFlow += layerData.teleportFlow * (1.0 - layerData.teleportWeight);
        node.data.enterFlow += (layerTeleportFlow[layerData.layerId] - layerData.teleportFlow) * layerData.teleportWeight;
      }
    }
    return;
  }
  // Per run: a second run on this instance, or a --parallel-trials worker's next
  // trial, would otherwise count the dangling flow again.
  m_sumDanglingFlow = 0.0;
  if (!m_config.isUndirectedClustering()) {
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      node.data.teleportFlow = alpha * node.data.flow;
      // Set by generateSubNetwork from the network, which still has the self-links
      if (node.dangling) {
        node.data.teleportFlow = node.data.flow;
        m_sumDanglingFlow += node.data.flow;
      }
    }
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
        // Self-links not included here, should not add to enter and exit flow in its enclosing module
        node.data.exitFlow += edge.flow;
        edge.neighbour->data.enterFlow += edge.flow;
      }
      if (m_config.recordsTeleportation()) {
        const double danglingFlow = node.dangling ? node.data.flow : 0.0;
        // Don't let self-teleportation add to the enter/exit flow (i.e. multiply with (1.0 - node.data.teleportWeight))
        node.data.exitFlow += (alpha * node.data.flow + beta * danglingFlow) * (1.0 - node.data.teleportWeight);
        node.data.enterFlow += (alpha * (1.0 - node.data.flow) + beta * (m_sumDanglingFlow - danglingFlow)) * node.data.teleportWeight;
      }
    }
  } else {
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      node.data.teleportFlow = alpha * node.data.flow;
      if (node.dangling) {
        node.data.teleportFlow = node.data.flow;
      }
      for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
        // Self-links not included here, should not add to enter and exit flow in its enclosing module
        double halfFlow = edge.flow / 2;
        node.data.exitFlow += halfFlow;
        edge.neighbour->data.exitFlow += halfFlow;
        node.data.enterFlow += halfFlow;
        edge.neighbour->data.enterFlow += halfFlow;
      }
    }
  }
}

// Aggregate node and enter/exit flow to all tree nodes
void PartitionSearch::aggregateFlowValuesFromLeafToRoot()
{
  for (auto& node : m_root.infomapTree()) {
    if (!node.isLeaf()) {
      node.data = {};
    }
  }

  // Aggregate flow from leaf nodes to root node
  unsigned int numLevels = 0;
  for (auto it = m_root.begin_post_depth_first(); !it.isEnd(); ++it) {
    auto& node = *it;
    if (!node.isRoot()) {
      node.parent->data.flow += node.data.flow;
      node.parent->data.teleportFlow += node.data.teleportFlow;
      node.parent->data.teleportWeight += node.data.teleportWeight;
    }
    // Don't aggregate enter and exit flow
    if (!node.isLeaf()) {
      node.index = it.depth(); // Use index to store the depth on modules
      node.data.enterFlow = 0.0;
      node.data.exitFlow = 0.0;
    } else
      numLevels = std::max(numLevels, it.depth());
  }

  if (std::abs(m_root.data.flow - 1.0) > 1e-10) {
    Console::warn(1, "Aggregated flow is not exactly 1.0, but {:.10g}.", m_root.data.flow);
  }

  // Aggregate enter and exit flow between modules
  EdgeScratch edgeScratch;
  for (auto& leafNode : m_leafNodes) {
    auto& leafNodeSource = *leafNode;
    for (const InfoEdge& edge : outEdges(leafNodeSource, edgeScratch)) {
      auto* leafNodeTarget = edge.neighbour;
      double linkFlow = edge.flow;
      double halfFlow = linkFlow / 2;

      InfoNode* node1 = leafNodeSource.parent;
      InfoNode* node2 = leafNodeTarget->parent;

      if (node1 == node2)
        continue;

      // First aggregate link flow until equal depth
      while (node1->index > node2->index) {
        if (m_config.isUndirectedClustering()) {
          node1->data.exitFlow += halfFlow;
          node1->data.enterFlow += halfFlow;
        } else {
          node1->data.exitFlow += linkFlow;
        }
        node1 = node1->parent;
      }
      while (node2->index > node1->index) {
        if (m_config.isUndirectedClustering()) {
          node2->data.enterFlow += halfFlow;
          node2->data.exitFlow += halfFlow;
        } else {
          node2->data.enterFlow += linkFlow;
        }
        node2 = node2->parent;
      }

      // Then aggregate link flow until equal parent
      while (node1 != node2) {
        if (m_config.isUndirectedClustering()) {
          node1->data.exitFlow += halfFlow;
          node1->data.enterFlow += halfFlow;
          node2->data.enterFlow += halfFlow;
          node2->data.exitFlow += halfFlow;
        } else {
          node1->data.exitFlow += linkFlow;
          node2->data.enterFlow += linkFlow;
        }
        node1 = node1->parent;
        node2 = node2->parent;
      }
    }
  }
  if (m_config.recordsTeleportation()) {
    Console::detail(1, "aggregating enter/exit flow for recorded teleportation, sum teleFlow {:g}", m_root.data.teleportFlow);

    for (auto& node : m_root.infomapTree()) {
      if (!node.isLeaf()) {
        // Don't code self-teleportation

        node.data.enterFlow += (m_root.data.teleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
        node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
      }
    }
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  // Regularized multilayer flow teleports within each layer, and the leaf nodes carry that
  // teleportation per layer, not in teleportFlow. A module M sends T_{M,l} (W_l - W_{M,l}) out
  // of layer l and receives (T_l - T_{M,l}) W_{M,l} there, as the optimizer prices it. Without
  // these terms, a tree deeper than two levels read back below the codelength the search
  // reported for it. The module keeps its per-layer sums, as consolidateModules leaves
  // them, for an optimizer that continues from this tree.
  std::unordered_map<InfoNode*, std::map<unsigned int, LayerTeleFlowData>> moduleLayerTeleFlow;
  std::map<unsigned int, LayerTeleFlowData> layerTeleFlow;
  for (const auto* leafNode : m_leafNodes) {
    for (const auto& layerData : leafNode->layerTeleFlowData()) {
      layerTeleFlow[layerData.layerId] += layerData;
      for (auto* module = leafNode->parent; module != nullptr && !module->isRoot(); module = module->parent) {
        auto& moduleLayerData = moduleLayerTeleFlow[module][layerData.layerId];
        moduleLayerData.layerId = layerData.layerId;
        moduleLayerData += layerData;
      }
    }
  }
  for (auto& moduleIt : moduleLayerTeleFlow) {
    auto& module = *moduleIt.first;
    auto& moduleLayerTele = module.ensureExtras().layerTeleFlowData;
    moduleLayerTele.clear();
    for (const auto& layerIt : moduleIt.second) {
      const auto& moduleLayerData = layerIt.second;
      const auto& layerData = layerTeleFlow[layerIt.first];
      module.data.exitFlow += moduleLayerData.teleportFlow * (layerData.teleportWeight - moduleLayerData.teleportWeight);
      module.data.enterFlow += (layerData.teleportFlow - moduleLayerData.teleportFlow) * moduleLayerData.teleportWeight;
      moduleLayerTele.push_back(moduleLayerData);
    }
  }
#endif
}

void PartitionSearch::transformNodeFlowToEnterFlow(InfoNode& parent)
{
  double sumFlow = 0.0;
  for (auto& module : m_root) {
    module.data.flow = module.data.enterFlow;
    sumFlow += module.data.flow;
  }
  parent.data.flow = sumFlow;
}

void PartitionSearch::resetFlowOnModules()
{
  // Reset flow on all modules
  for (auto& module : m_root.infomapTree()) {
    if (!module.isLeaf())
      module.data.flow = 0.0;
  }
  // Aggregate flow from leaf nodes up in the tree
  for (InfoNode* n : m_leafNodes) {
    double leafNodeFlow = n->data.flow;
    InfoNode* module = n->parent;
    do {
      module->data.flow += leafNodeFlow;
      module = module->parent;
    } while (module != nullptr);
  }
}

} // namespace infomap
