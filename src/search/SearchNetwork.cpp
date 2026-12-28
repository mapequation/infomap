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
#include "../network/LinkStatistics.h"
#include "../network/Network.h"
#include "../objective/BipartiteMapEquation.h"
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
  // is at most half full. A std::unordered_map allocates each entry, which takes about 1 %
  // of a whole run.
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

  // Whether the per-layer teleportation has any flow. Without it the nodes need no data for the
  // layers, which takes memory for each and a lookup in every move. It is all or nothing: a node
  // that does not teleport itself still pays for the flow that its module teleports away.
  bool teleportsWithinLayers(const Network& network)
  {
    return std::any_of(network.nodes().begin(), network.nodes().end(), [](const auto& node) {
      return node.second.teleportsWithinLayer && node.second.teleFlow > 0;
    });
  }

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

  bool canUseLeafLevelEdges(const Config& config, const std::vector<InfoNode*>& leafNodes)
  {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    // The lossy map equation reads the stored edges of the leaf nodes
    if (config.lossy)
      return false;
#else
    static_cast<void>(config);
#endif
    return LeafLevelEdges::supports(leafNodes);
  }

  void addLeafEdges(ModuleTree& tree, const Network& network, const LinkStatistics& links)
  {
    tree.reserveLeafEdges(links.outDegree, links.inDegree);

    // Self-links are left out, as they don't change the enter and exit flow of any module
    const auto& leafs = tree.leafNodes();
    network.forEachCodedLink([&](unsigned int source, unsigned int target, double flow) {
      if (source != target)
        leafs[source]->addOutEdge(*leafs[target], flow);
    });
  }

  void describeMarkovTime(const Config& config)
  {
    if (std::abs(config.markovTime - 1) > 1e-3)
      Console::detail(1, "rescale link flow with global Markov time {:g}", config.markovTime);
    if (config.variableMarkovTime) {
      Console::detail(1, "rescale link flow with variable Markov time");
      if (std::abs(config.variableMarkovTimeDamping - 1) > 1e-9)
        Console::detail(1, "use variable Markov time strength {:g}", config.variableMarkovTimeDamping);
    }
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

void PartitionSearch::initNetwork(Network& network, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  m_tree.clear();
  generateSubNetwork(network, std::move(leafLevel));

  initOptimizer();

  // After the objective is made, and before init() prices the network with it
  if (m_config.entropyBiasCorrection)
    objective().setNetworkProperties(network);

  init();
}

void PartitionSearch::initNetwork(InfoNode& parent, bool asSuperNetwork, bool onlyLinkedNodes)
{
  generateSubNetwork(parent, onlyLinkedNodes);

  if (asSuperNetwork) {
    useEnterFlowAsFlow(root());
    if (m_config.usesBipartiteMapEquation())
      BipartiteMapEquation::useEnterDifferencesAsFlowDifferences(root());
  }

  // Before init() prices the one-level codelength with it.
  objective().setNumNodes(numLeafNodes());

  init();
}

void PartitionSearch::generateSubNetwork(Network& network, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  m_config.numMetaDataDimensions = network.numMetaDataColumns();
  Console::detail(1, "build internal network with {} nodes and {} links", network.numNodes(), network.numLinks());
  if (!network.metaData().empty())
    Console::detail(1, "with {} meta-data records in {} dimensions", network.metaData().size(), m_config.numMetaDataDimensions);

  makeLeafNodes(network);

  describeMarkovTime(m_config);
  const auto links = calcLinkStatistics(network, m_config.isUndirectedFlow());
  m_entropyRate = 0.0;
  m_maxEntropy = 0.0;
  m_maxFlow = 0.0;
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    const double flow = leafNodes()[i]->data.flow;
    m_entropyRate += flow * links.entropy[i];
    m_maxEntropy = std::max(m_maxEntropy, links.entropy[i]);
    m_maxFlow = std::max(m_maxFlow, flow);
  }

  m_networkHasLinks = network.numLinks() != 0;
  m_virtualLeafEdges = nullptr;
  if (leafLevel != nullptr && canUseLeafLevelEdges(m_config, leafNodes())) {
    m_tree.useLeafLevelEdges(std::move(leafLevel));
    return;
  }
  if (canUseVirtualLeafEdges(m_config, network)) {
    Console::detail(1, "reading the links between state nodes from their factored form");
    m_tree.useVirtualLeafEdges(network.sharedImplicitLinks(), m_config.markovTime);
    m_virtualLeafEdges = m_tree.virtualLeafEdges();
    return;
  }

  addLeafEdges(m_tree, network, links);
}

void PartitionSearch::makeLeafNodes(const Network& network)
{
  m_tree.reserveLeafNodes(network.numNodes());
  const bool haveLayerTeleportFlow = m_config.isRegularizedMultilayerFlow() && teleportsWithinLayers(network);
  double sumNodeFlow = 0.0;
  double sumTeleFlow = 0.0;

  for (const auto& nodeIt : network.nodes()) {
    const auto& networkNode = nodeIt.second;
    InfoNode& node = m_tree.addLeafNode(m_tree.makeNode(networkNode.flow, networkNode.id, networkNode.physicalId, networkNode.layerId));
    node.data.teleportWeight = networkNode.teleportWeight;
    node.data.teleportFlow = networkNode.teleportsWithinLayer ? 0.0 : networkNode.teleFlow;
    node.data.exitFlow = networkNode.exitFlow;
    node.data.enterFlow = networkNode.enterFlow;
    if (m_config.usesBipartiteMapEquation())
      BipartiteMapEquation::setDifferences(node.data, networkNode.physicalId < network.bipartiteStartId(), m_config.nodeTypeFlippingRate);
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
  }
  root().data.flow = sumNodeFlow;
  root().data.teleportFlow = sumTeleFlow;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);
}

void PartitionSearch::generateSubNetwork(InfoNode& parent, bool onlyLinkedNodes)
{
  root().setOwner(parent);
  root().data = parent.data;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  root().lossyEntropy = parent.lossyEntropy;
  root().lossyFlowLogFlow = parent.lossyFlowLogFlow;
#endif

  const CloneIndices cloneIndices(parent, onlyLinkedNodes ? listLinkedChildren(*this, parent) : std::vector<bool>());
  const InnerLinks links = findInnerLinks(*this, parent, cloneIndices);
  Console::detail(1, "generate sub network with {} nodes", cloneIndices.numClones());

  m_tree.reserveLeafNodes(cloneIndices.numClones());
  unsigned int childIndex = 0;
  for (InfoNode& node : parent) {
    node.index = childIndex;
    if (cloneIndices.ofChild(childIndex++) == NodeIndexTable::notFound)
      continue;
    NodePtr clone = m_tree.makeNode(node);
    clone->initClean();
    m_tree.addLeafNode(std::move(clone));
  }
  m_tree.reserveLeafEdges(links.outDegree, links.inDegree);

  const auto& leafs = leafNodes();
  EdgeScratch edgeScratch;
  auto target = links.targets.cbegin();
  childIndex = 0;
  for (InfoNode& node : parent) {
    const unsigned int source = cloneIndices.ofChild(childIndex++);
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      if (*target != NodeIndexTable::notFound)
        leafs[source]->addOutEdge(*leafs[*target], edge.flow);
      ++target;
    }
  }
}

void PartitionSearch::init()
{
  useIndexCodelengthOfObjective();
  initObjectiveForNetwork();

  // The codelength of the partition with one module, and not of the root alone, since
  // --preferred-number-of-modules adds a term for the number of modules
  m_oneLevelCodelength = calcCodelength(root()) + calcTreeCodelengthCost(1);
  Console::detail(1, "one-level codelength: {}", logText(m_oneLevelCodelength));
}

} // namespace infomap
