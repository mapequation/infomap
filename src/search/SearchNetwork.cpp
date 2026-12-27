/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "SearchLog.h"
#include "TreeFlow.h"
#include "../network/Network.h"
#include "../utils/Console.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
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

  // Whether the leaf nodes can get their edges when asked from the links of the network in
  // factored form, instead of storing one for every link that form stands for
  bool canUseVirtualLeafEdges(const Config& config, const Network& network)
  {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    // The lossy map equation reads the stored edges of the leaf nodes
    if (config.lossy)
      return false;
#endif
    // Variable Markov time scales single edges, and several threads cannot share the scratch space
    return network.haveImplicitLinks() && !config.variableMarkovTime && !config.innerParallelization && VirtualLeafEdges::supports(network);
  }

  // The index among the clones in a sub-network of each child that they are made from
  class CloneIndices {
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
  struct InnerLinks {
    // Of each link from a child, in the order they are iterated in. notFound for one that leaves.
    std::vector<unsigned int> targets;
    std::vector<unsigned int> outDegree;
    std::vector<unsigned int> inDegree;
  };

  std::vector<bool> listLinkedChildren(const PartitionSearch& search, const InfoNode& parent)
  {
    std::vector<bool> isLinked;
    isLinked.reserve(parent.childDegree());
    for (const InfoNode& node : parent)
      isLinked.push_back(search.degree(node) != 0);
    return isLinked;
  }

  InnerLinks findInnerLinks(const PartitionSearch& search, InfoNode& parent, const CloneIndices& cloneIndices)
  {
    // Whether a link stays within the parent is decided from the children of the parent, and not
    // from the parent of the neighbour. In the recursive search, the task that owns a neighbouring
    // module moves its nodes to other modules at the same time, so to read that is a data race.
    const NodeIndexTable children(parent);

    InnerLinks links;
    links.outDegree.assign(cloneIndices.numClones(), 0);
    links.inDegree.assign(cloneIndices.numClones(), 0);
    PartitionSearch::EdgeScratch edgeScratch;
    unsigned int childIndex = 0;
    for (InfoNode& node : parent) {
      const unsigned int source = cloneIndices.ofChild(childIndex++);
      for (const InfoEdge& edge : search.outEdges(node, edgeScratch)) {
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
} // namespace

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

  initEnterExitFlow(*this);
  init();
}

void PartitionSearch::initNetwork(InfoNode& parent, bool asSuperNetwork, bool onlyLinkedNodes)
{
  m_originalLeafNodes.clear();
  generateSubNetwork(parent, onlyLinkedNodes);

  if (asSuperNetwork)
    useEnterFlowAsFlow(m_root);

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
  if (canUseVirtualLeafEdges(m_config, network)) {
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
    InfoNode& node = m_root.addChild(makeNode(networkNode.flow, networkNode.id, networkNode.physicalId, networkNode.layerId));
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
    m_leafNodes.push_back(&node);
  }
  m_root.data.flow = sumNodeFlow;
  m_root.data.teleportFlow = sumTeleFlow;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);
}

void PartitionSearch::generateSubNetwork(InfoNode& parent, bool onlyLinkedNodes)
{
  m_root.setOwner(parent);
  m_root.data = parent.data;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  m_root.lossyEntropy = parent.lossyEntropy;
  m_root.lossyFlowLogFlow = parent.lossyFlowLogFlow;
#endif

  const CloneIndices cloneIndices(parent, onlyLinkedNodes ? listLinkedChildren(*this, parent) : std::vector<bool>());
  const InnerLinks links = findInnerLinks(*this, parent, cloneIndices);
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
    NodePtr newNode = makeNode(node);
    newNode->initClean();
    InfoNode& clone = m_root.addChild(std::move(newNode));
    nextEdges = clone.useEdgeBlock(nextEdges, links.outDegree[cloneIndex], links.inDegree[cloneIndex]);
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

void PartitionSearch::init()
{
  initObjectiveForNetwork();

  // The codelength of the partition with one module, and not of the root alone, since
  // --preferred-number-of-modules adds a term for the number of modules
  m_oneLevelCodelength = calcCodelength(m_root) + calcTreeCodelengthCost(1);
  Console::detail(1, "one-level codelength: {}", logText(m_oneLevelCodelength));
}

} // namespace infomap
