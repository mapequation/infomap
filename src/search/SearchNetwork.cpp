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

  // Of the links of each node, except the one to itself
  struct LinkStatistics {
    std::vector<unsigned int> outDegree;
    std::vector<unsigned int> inDegree;
    std::vector<double> entropy; // Of the weights
  };

  LinkStatistics calcLinkStatistics(const Network& network, bool isUndirected)
  {
    const auto numNodes = network.numNodes();
    LinkStatistics links { std::vector<unsigned int>(numNodes, 0), std::vector<unsigned int>(numNodes, 0), std::vector<double>(numNodes, 0.0) };
    std::vector<double> sumWeight(numNodes, 0.0);
    network.forEachLink([&](unsigned int source, unsigned int target, double weight, double) {
      if (source == target)
        return;
      ++links.outDegree[source];
      ++links.inDegree[target];
      const double weightEntropy = infomath::plogp(weight);
      links.entropy[source] -= weightEntropy;
      sumWeight[source] += weight;
      if (isUndirected) {
        links.entropy[target] -= weightEntropy;
        sumWeight[target] += weight;
      }
    });
    for (unsigned int i = 0; i < numNodes; ++i)
      links.entropy[i] = sumWeight[i] > 1e-9 ? (links.entropy[i] + infomath::plogp(sumWeight[i])) / sumWeight[i] : 0;
    return links;
  }

  // Whether the per-layer teleportation has any flow. Without it the nodes need no data for the
  // layers, which takes memory for each and a lookup in every move. It is all or nothing: a node
  // that does not teleport itself still pays for the flow that its module teleports away.
  bool teleportsWithinLayers(const Network& network)
  {
    return std::any_of(network.nodes().begin(), network.nodes().end(), [](const auto& node) {
      return node.second.teleportsWithinLayer && node.second.teleFlow > 0;
    });
  }

  // The room for the edges of all nodes in one block, each stored at both of its ends
  std::unique_ptr<InfoEdge[]> makeEdgeBlock(const std::vector<unsigned int>& outDegree, const std::vector<unsigned int>& inDegree)
  {
    const auto numOutEdges = std::accumulate(outDegree.begin(), outDegree.end(), std::size_t { 0 });
    return std::unique_ptr<InfoEdge[]>(new InfoEdge[std::accumulate(inDegree.begin(), inDegree.end(), numOutEdges)]);
  }

  /**
   * The Markov time of each link with --variable-markov-time: long where the walk has few ways to
   * go, and short where it has many. It is the largest local scale over the one of the link.
   */
  class VariableMarkovTime {
  public:
    VariableMarkovTime(const Config& config, const std::vector<InfoNode*>& leafNodes, const std::vector<double>& entropy, double sumDegree)
        : m_isUndirected(config.isUndirectedFlow()), m_minScale(config.variableMarkovTimeMinLocalScale)
    {
      const double damping = config.variableMarkovTimeDamping;
      double maxFlow = 0.0;
      double maxEntropy = 0.0;
      m_scale.reserve(leafNodes.size());
      for (std::size_t i = 0; i < leafNodes.size(); ++i) {
        const double flow = leafNodes[i]->data.flow;
        maxFlow = std::max(maxFlow, flow);
        maxEntropy = std::max(maxEntropy, entropy[i]);
        m_scale.push_back(damping < 0 ? infomath::linlog(pow(2.0, entropy[i]), -damping) : infomath::linlog(std::max(m_minScale, flow * sumDegree), damping));
      }
      // maxFlow * sumDegree is the largest effective degree. With the walk's own flow it is at
      // least 1, but node weights as flow or the teleportation flow under --regularized can put
      // it below, and its log would scale the links by a negative Markov time.
      m_maxScale = damping < 0 ? infomath::linlog(pow(2.0, maxEntropy), -damping) : infomath::linlog(std::max(1.0, maxFlow * sumDegree), damping);
      // The local scales are at least m_minScale, so the largest one is too. Otherwise a largest
      // effective degree below 2 would scale every link by less than 1, and by 0 at degree 1.
      m_maxScale = std::max(m_minScale, m_maxScale);
    }

    double of(unsigned int source, unsigned int target) const
    {
      // Under undirected flow a link takes the larger scale of its two ends, so that it does not
      // depend on the direction it is listed in
      const double scale = m_isUndirected ? std::max(m_scale[source], m_scale[target]) : m_scale[source];
      return m_maxScale / std::max(m_minScale, scale);
    }

  private:
    bool m_isUndirected;
    double m_minScale;
    double m_maxScale = 0.0;
    std::vector<double> m_scale; // Of each node
  };
} // namespace

// The index among the clones in a sub-network of each child that they are made from
class PartitionSearch::CloneIndices {
public:
  // Clones all children, in their order, unless isCloned says which
  CloneIndices(const InfoNode& parent, const std::vector<bool>& isCloned) : m_numClones(parent.childDegree())
  {
    if (isCloned.empty())
      return;
    m_numClones = 0;
    m_indices.reserve(isCloned.size());
    for (const bool cloned : isCloned)
      m_indices.push_back(cloned ? m_numClones++ : NodeIndexTable::notFound);
  }

  unsigned int numClones() const noexcept { return m_numClones; }
  unsigned int ofChild(unsigned int childIndex) const noexcept { return m_indices.empty() ? childIndex : m_indices[childIndex]; }

private:
  unsigned int m_numClones;
  std::vector<unsigned int> m_indices; // Empty if all are cloned
};

// The links between the children of a node, by the indices of their clones
struct PartitionSearch::InnerLinks {
  // Of each link from a child, in the order they are iterated in. notFound for one that leaves.
  std::vector<unsigned int> targets;
  std::vector<unsigned int> outDegree;
  std::vector<unsigned int> inDegree;
};

void PartitionSearch::initNetwork(Network& network)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  m_originalLeafNodes.clear();
  if (m_root.firstChild() != nullptr || m_root.collapsedFirstChild() != nullptr) {
    m_root.deleteChildren();
    m_leafNodes.clear();
  }
  generateSubNetwork(network);

  initOptimizer();

  // After the objective is made, and before init() prices the network with it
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
  m_config.numMetaDataDimensions = network.numMetaDataColumns();
  Console::detail(1, "build internal network with {} nodes and {} links", network.numNodes(), network.numLinks());
  if (!network.metaData().empty())
    Console::detail(1, "with {} meta-data records in {} dimensions", network.metaData().size(), m_config.numMetaDataDimensions);

  makeLeafNodes(network);

  if (std::abs(m_config.markovTime - 1) > 1e-3)
    Console::detail(1, "rescale link flow with global Markov time {:g}", m_config.markovTime);
  if (m_config.variableMarkovTime) {
    Console::detail(1, "rescale link flow with variable Markov time");
    if (std::abs(m_config.variableMarkovTimeDamping - 1) > 1e-9)
      Console::detail(1, "use variable Markov time strength {:g}", m_config.variableMarkovTimeDamping);
  }

  const auto links = calcLinkStatistics(network, m_config.isUndirectedFlow());
  m_entropyRate = 0.0;
  m_maxEntropy = 0.0;
  m_maxFlow = 0.0;
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    const double flow = m_leafNodes[i]->data.flow;
    m_entropyRate += flow * links.entropy[i];
    m_maxEntropy = std::max(m_maxEntropy, links.entropy[i]);
    m_maxFlow = std::max(m_maxFlow, flow);
  }

  m_networkHasLinks = network.numLinks() != 0;
  m_virtualLeafEdges = nullptr;
  m_ownVirtualLeafEdges.reset();
  m_leafEdges.reset();
  if (canUseVirtualLeafEdges(network)) {
    Console::detail(1, "reading the links between state nodes from their factored form");
    m_ownVirtualLeafEdges = std::make_unique<VirtualLeafEdges>(network.sharedImplicitLinks(), m_leafNodes, m_config.markovTime);
    m_virtualLeafEdges = m_ownVirtualLeafEdges.get();
    return;
  }

  m_leafEdges = makeEdgeBlock(links.outDegree, links.inDegree);
  InfoEdge* nextEdges = m_leafEdges.get();
  for (unsigned int i = 0; i < numLeafNodes(); ++i)
    nextEdges = m_leafNodes[i]->useEdgeBlock(nextEdges, links.outDegree[i], links.inDegree[i]);

  std::unique_ptr<const VariableMarkovTime> markovTime;
  // Without links, there is nothing to rescale
  if (m_config.variableMarkovTime && network.sumDegree() > 0)
    markovTime = std::make_unique<VariableMarkovTime>(m_config, m_leafNodes, links.entropy, network.sumDegree());

  // Self-links are left out, as they don't change the enter and exit flow of any module. The
  // scaled flow stays on the edges of the tree and is not written back to the network, which
  // the workers of --parallel-trials share and getLinks(flow=True) reads.
  network.forEachLink([&](unsigned int source, unsigned int target, double, double flow) {
    if (source == target)
      return;
    double linkFlow = flow * m_config.markovTime;
    if (markovTime != nullptr)
      linkFlow *= markovTime->of(source, target);
    m_leafNodes[source]->addOutEdge(*m_leafNodes[target], linkFlow);
  });
}

void PartitionSearch::makeLeafNodes(const Network& network)
{
  m_leafNodes.reserve(network.numNodes());
  m_nodePool.reserve(network.numNodes());
  const bool haveLayerTeleportFlow = m_config.isRegularizedMultilayerFlow() && teleportsWithinLayers(network);
  double sumNodeFlow = 0.0;
  double sumTeleFlow = 0.0;

  for (const auto& nodeIt : network.nodes()) {
    const auto& networkNode = nodeIt.second;
    InfoNode& node = allocNode(networkNode.flow, networkNode.id, networkNode.physicalId, networkNode.layerId);
    node.data.teleportWeight = networkNode.teleportWeight;
    node.data.teleportFlow = networkNode.teleportsWithinLayer ? 0.0 : networkNode.teleFlow;
    node.data.exitFlow = networkNode.exitFlow;
    node.data.enterFlow = networkNode.enterFlow;
    // The tree has no self-links, so a node whose only out-link is one has no out-edges there,
    // but the flow calculation did not take it for dangling
    node.dangling = network.isDangling(network.indexOfId(networkNode.id));
    if (haveLayerTeleportFlow)
      node.ensureExtras().layerTeleFlowData.emplace_back(networkNode.layerId, networkNode.teleFlow, networkNode.teleportWeight);
    if (m_config.haveMetaData()) {
      const auto meta = network.metaData().find(networkNode.id);
      node.ensureExtras().metaData = meta != network.metaData().end() ? meta->second : std::vector<int>(m_config.numMetaDataDimensions, -1);
    }
    sumNodeFlow += node.data.flow;
    sumTeleFlow += node.data.teleportFlow;
    m_root.addChild(&node);
    m_leafNodes.push_back(&node);
  }
  m_root.data.flow = sumNodeFlow;
  m_root.data.teleportFlow = sumTeleFlow;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);
}

bool PartitionSearch::canUseVirtualLeafEdges(const Network& network) const
{
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // The lossy map equation reads the stored edges of the leaf nodes
  if (m_config.lossy)
    return false;
#endif
  // Variable Markov time scales single edges, and several threads cannot share the scratch space
  return network.haveImplicitLinks() && !m_config.variableMarkovTime && !m_config.innerParallelization && VirtualLeafEdges::supports(network);
}

void PartitionSearch::generateSubNetwork(InfoNode& parent, bool onlyLinkedNodes)
{
  m_root.setOwner(parent);
  m_root.data = parent.data;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  m_root.lossyEntropy = parent.lossyEntropy;
  m_root.lossyFlowLogFlow = parent.lossyFlowLogFlow;
#endif

  const CloneIndices cloneIndices(parent, onlyLinkedNodes ? listLinkedChildren(parent) : std::vector<bool>());
  const InnerLinks links = findInnerLinks(parent, cloneIndices);
  Console::detail(1, "generate sub network with {} nodes", cloneIndices.numClones());

  // Reserved to the exact number, as the recursion keeps many of these networks at once
  m_nodePool.reserve(cloneIndices.numClones());
  m_leafNodes.reserve(cloneIndices.numClones());
  m_leafEdges = makeEdgeBlock(links.outDegree, links.inDegree);
  InfoEdge* nextEdges = m_leafEdges.get();
  unsigned int childIndex = 0;
  for (InfoNode& node : parent) {
    node.index = childIndex;
    const unsigned int cloneIndex = cloneIndices.ofChild(childIndex++);
    if (cloneIndex == NodeIndexTable::notFound)
      continue;
    InfoNode& clone = allocNode(node);
    clone.initClean();
    nextEdges = clone.useEdgeBlock(nextEdges, links.outDegree[cloneIndex], links.inDegree[cloneIndex]);
    m_root.addChild(&clone);
    m_leafNodes.push_back(&clone);
  }

  EdgeScratch edgeScratch;
  auto target = links.targets.cbegin();
  childIndex = 0;
  for (InfoNode& node : parent) {
    const unsigned int source = cloneIndices.ofChild(childIndex++);
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      if (*target != NodeIndexTable::notFound)
        m_leafNodes[source]->addOutEdge(*m_leafNodes[*target], edge.flow);
      ++target;
    }
  }
}

std::vector<bool> PartitionSearch::listLinkedChildren(const InfoNode& parent) const
{
  std::vector<bool> isLinked;
  isLinked.reserve(parent.childDegree());
  for (const InfoNode& node : parent)
    isLinked.push_back(degree(node) != 0);
  return isLinked;
}

PartitionSearch::InnerLinks PartitionSearch::findInnerLinks(InfoNode& parent, const CloneIndices& cloneIndices) const
{
  // Whether a link stays within the parent is decided from the children of the parent, and not
  // from the parent of the neighbour. In the recursive search, the task that owns a neighbouring
  // module moves its nodes to other modules at the same time, so to read that is a data race.
  const NodeIndexTable children(parent);

  InnerLinks links;
  links.outDegree.assign(cloneIndices.numClones(), 0);
  links.inDegree.assign(cloneIndices.numClones(), 0);
  EdgeScratch edgeScratch;
  unsigned int childIndex = 0;
  for (InfoNode& node : parent) {
    const unsigned int source = cloneIndices.ofChild(childIndex++);
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      const unsigned int child = children.find(edge.neighbour);
      const unsigned int target = child == NodeIndexTable::notFound ? child : cloneIndices.ofChild(child);
      links.targets.push_back(target);
      if (target != NodeIndexTable::notFound) {
        ++links.outDegree[source];
        ++links.inDegree[target];
      }
    }
  }
  return links;
}

void PartitionSearch::init()
{
  initObjectiveForNetwork();

  // The codelength of the partition with one module, and not of the root alone, since
  // --preferred-number-of-modules adds a term for the number of modules
  m_oneLevelCodelength = calcCodelength(m_root) + calcTreeCodelengthCost(1);
  Console::detail(1, "one-level codelength: {}", logText(m_oneLevelCodelength));
}

void PartitionSearch::initEnterExitFlow()
{
  for (InfoNode* node : m_leafNodes)
    node->data.enterFlow = node->data.exitFlow = 0.0;

  if (m_config.usesRegularizedFlow()) {
    initRegularizedEnterExitFlow();
    return;
  }

  // The flow calculation gives the teleportation of the nodes only under --regularized
  const double alpha = m_config.teleportationProbability;
  double sumDanglingFlow = 0.0;
  for (InfoNode* node : m_leafNodes) {
    node->data.teleportFlow = node->dangling ? node->data.flow : alpha * node->data.flow;
    if (node->dangling)
      sumDanglingFlow += node->data.flow;
  }

  const double beta = 1.0 - alpha;
  const bool addTeleportation = !m_config.isUndirectedClustering() && m_config.recordsTeleportation();
  EdgeScratch edgeScratch;
  for (InfoNode* n : m_leafNodes) {
    InfoNode& node = *n;
    addFlowOfOutEdges(node, edgeScratch);
    if (addTeleportation) {
      // Without the teleportation to the node itself
      const double danglingFlow = node.dangling ? node.data.flow : 0.0;
      node.data.exitFlow += (alpha * node.data.flow + beta * danglingFlow) * (1.0 - node.data.teleportWeight);
      node.data.enterFlow += (alpha * (1.0 - node.data.flow) + beta * (sumDanglingFlow - danglingFlow)) * node.data.teleportWeight;
    }
  }
}

// The enter and exit flow are the flow on the links plus the teleportation to and from other
// nodes, as aggregateFlowValuesFromLeafToRoot() and the optimizer price them. The node flow less
// the teleportation to the node itself is the same only when the node flow is the walk's own, and
// not with node weights as flow or with another Markov time than 1.
void PartitionSearch::initRegularizedEnterExitFlow()
{
  // Regularized multilayer flow teleports within a layer, so the flow that enters a node by
  // teleportation comes from the other nodes in its layer
  std::map<unsigned int, double> layerTeleportFlow;
  for (const InfoNode* node : m_leafNodes) {
    for (const auto& layerData : node->layerTeleFlowData())
      layerTeleportFlow[layerData.layerId] += layerData.teleportFlow;
  }
  const double sumTeleportFlow = m_root.data.teleportFlow;
  EdgeScratch edgeScratch;
  for (InfoNode* n : m_leafNodes) {
    InfoNode& node = *n;
    addFlowOfOutEdges(node, edgeScratch);
    node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
    node.data.enterFlow += (sumTeleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
    for (const auto& layerData : node.layerTeleFlowData()) {
      node.data.exitFlow += layerData.teleportFlow * (1.0 - layerData.teleportWeight);
      node.data.enterFlow += (layerTeleportFlow[layerData.layerId] - layerData.teleportFlow) * layerData.teleportWeight;
    }
  }
}

void PartitionSearch::addFlowOfOutEdges(InfoNode& node, EdgeScratch& edgeScratch)
{
  if (m_config.isUndirectedClustering()) {
    // Half of the flow goes in each direction
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      const double halfFlow = edge.flow / 2;
      node.data.exitFlow += halfFlow;
      edge.neighbour->data.exitFlow += halfFlow;
      node.data.enterFlow += halfFlow;
      edge.neighbour->data.enterFlow += halfFlow;
    }
  } else {
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      node.data.exitFlow += edge.flow;
      edge.neighbour->data.enterFlow += edge.flow;
    }
  }
}

void PartitionSearch::aggregateFlowValuesFromLeafToRoot()
{
  aggregateNodeFlow();
  if (std::abs(m_root.data.flow - 1.0) > 1e-10)
    Console::warn(1, "Aggregated flow is not exactly 1.0, but {:.10g}.", m_root.data.flow);

  aggregateLinkFlow();

  if (m_config.recordsTeleportation()) {
    Console::detail(1, "aggregating enter/exit flow for recorded teleportation, sum teleFlow {:g}", m_root.data.teleportFlow);
    for (InfoNode& node : m_root.infomapTree()) {
      if (node.isLeaf())
        continue;
      // Without the teleportation within the module
      node.data.enterFlow += (m_root.data.teleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
      node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
    }
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  aggregateLayerTeleportation();
#endif
}

void PartitionSearch::aggregateNodeFlow()
{
  for (InfoNode& node : m_root.infomapTree()) {
    if (!node.isLeaf())
      node.data = {};
  }
  for (auto it = m_root.begin_post_depth_first(); !it.isEnd(); ++it) {
    InfoNode& node = *it;
    if (!node.isRoot()) {
      node.parent()->data.flow += node.data.flow;
      node.parent()->data.teleportFlow += node.data.teleportFlow;
      node.parent()->data.teleportWeight += node.data.teleportWeight;
    }
    if (!node.isLeaf())
      node.index = it.depth(); // For aggregateLinkFlow()
  }
}

void PartitionSearch::aggregateLinkFlow()
{
  const bool isUndirected = m_config.isUndirectedClustering();
  EdgeScratch edgeScratch;
  for (InfoNode* leafNode : m_leafNodes) {
    for (const InfoEdge& edge : outEdges(*leafNode, edgeScratch)) {
      const double exitFlow = isUndirected ? edge.flow / 2 : edge.flow;
      const double returnFlow = isUndirected ? edge.flow / 2 : 0.0;
      const auto leave = [&](InfoNode*& module) {
        module->data.exitFlow += exitFlow;
        module->data.enterFlow += returnFlow;
        module = module->parent();
      };
      const auto enter = [&](InfoNode*& module) {
        module->data.enterFlow += exitFlow;
        module->data.exitFlow += returnFlow;
        module = module->parent();
      };

      // The link leaves and enters every module up to the one that holds both of its ends
      InfoNode* source = leafNode->parent();
      InfoNode* target = edge.neighbour->parent();
      while (source->index > target->index)
        leave(source);
      while (target->index > source->index)
        enter(target);
      while (source != target) {
        leave(source);
        enter(target);
      }
    }
  }
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
// Regularized multilayer flow teleports within each layer, and the leaf nodes have that
// teleportation per layer and not in teleportFlow. A module M sends T_{M,l} (W_l - W_{M,l}) out
// of layer l and receives (T_l - T_{M,l}) W_{M,l} there, as the optimizer prices it. The module
// keeps its sums for each layer, as consolidateModules() leaves them, for an optimizer that
// continues from this tree.
void PartitionSearch::aggregateLayerTeleportation()
{
  std::unordered_map<InfoNode*, std::map<unsigned int, LayerTeleFlowData>> layersOfModule;
  std::map<unsigned int, LayerTeleFlowData> layers;
  for (const InfoNode* leafNode : m_leafNodes) {
    for (const auto& layerData : leafNode->layerTeleFlowData()) {
      layers[layerData.layerId] += layerData;
      for (InfoNode* module = leafNode->parent(); module != nullptr && !module->isRoot(); module = module->parent()) {
        auto& moduleLayerData = layersOfModule[module][layerData.layerId];
        moduleLayerData.layerId = layerData.layerId;
        moduleLayerData += layerData;
      }
    }
  }
  for (const auto& moduleIt : layersOfModule) {
    InfoNode& module = *moduleIt.first;
    auto& moduleLayers = module.ensureExtras().layerTeleFlowData;
    moduleLayers.clear();
    for (const auto& layerIt : moduleIt.second) {
      const auto& inModule = layerIt.second;
      const auto& inLayer = layers[layerIt.first];
      module.data.exitFlow += inModule.teleportFlow * (inLayer.teleportWeight - inModule.teleportWeight);
      module.data.enterFlow += (inLayer.teleportFlow - inModule.teleportFlow) * inModule.teleportWeight;
      moduleLayers.push_back(inModule);
    }
  }
}
#endif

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
    const double leafNodeFlow = n->data.flow;
    for (InfoNode* module = n->parent(); module != nullptr; module = module->parent())
      module->data.flow += leafNodeFlow;
  }
}

} // namespace infomap
