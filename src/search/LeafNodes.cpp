/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionTree.h"
#include "TreeFlow.h"
#include "../config/Config.h"
#include "../core/EdgeScratch.h"
#include "../core/FlowData.h"
#include "../core/InfoEdge.h"
#include "../core/InfoNode.h"
#include "../core/LeafData.h"
#include "../core/LeafIds.h"
#include "../core/ModuleTree.h"
#include "../flow/NetworkFlow.h"
#include "../network/LinkStatistics.h"
#include "../network/Network.h"
#include "../utils/Console.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

namespace {
  // The position of each child of a module, by its number: an open-addressing hash table that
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
      m_slots.resize(capacity, { notFound, 0 });
      unsigned int index = 0;
      for (const InfoNode& node : parent) {
        std::size_t slot = firstSlot(node.number);
        while (m_slots[slot].number != notFound)
          slot = (slot + 1) & (m_slots.size() - 1);
        m_slots[slot] = { node.number, index++ };
      }
    }

    unsigned int find(unsigned int number) const
    {
      for (std::size_t slot = firstSlot(number);; slot = (slot + 1) & (m_slots.size() - 1)) {
        if (m_slots[slot].number == number)
          return m_slots[slot].index;
        if (m_slots[slot].number == notFound)
          return notFound;
      }
    }

  private:
    struct Slot {
      unsigned int number;
      unsigned int index;
    };

    // The top bits of a multiplicative hash; capacity 4 takes the top 2.
    std::size_t firstSlot(unsigned int number) const
    {
      return static_cast<std::size_t>((std::uint64_t { number } * 0x9E3779B97F4A7C15ull) >> m_shift);
    }

    unsigned int m_shift = 62;
    std::vector<Slot> m_slots;
  };

  // Between any nodes: what stays within a layer is kept apart, by layer
  std::vector<TeleportFlow> teleportFlowOf(const NetworkFlow& flow, unsigned int numNodes)
  {
    std::vector<TeleportFlow> teleportFlow;
    teleportFlow.reserve(numNodes);
    for (unsigned int i = 0; i < numNodes; ++i) {
      const auto node = flow.node(i);
      TeleportFlow teleport;
      teleport.teleportFlow = flow.teleportsInGroups() ? 0.0 : node.teleportFlow;
      teleport.teleportWeight = node.teleportWeight;
      teleportFlow.push_back(teleport);
    }
    return teleportFlow;
  }

  LeafIds idsOf(const Network& network)
  {
    LeafIds ids;
    ids.reset(network.numNodes());
    for (const auto& node : network.nodes())
      ids.add(node.second.id, node.second.physicalId, node.second.layerId);
    return ids;
  }

  // Whether the teleportation that depends on where it starts has any flow. Without it the nodes need
  // no data for it, which takes memory for each and a lookup in every move. It is all or nothing: a node
  // that does not teleport itself still pays for the flow that its module teleports away.
  bool haveFlowInGroups(const NetworkFlow& flow)
  {
    return flow.teleportsInGroups() && std::any_of(flow.nodes.begin(), flow.nodes.end(), [](const auto& node) { return node.teleportFlow > 0; });
  }

  // Whether the leaf nodes can get their edges when asked from the links of the network in
  // factored form, instead of storing one for every link that form stands for
  bool canUseVirtualLeafEdges(const Config& config, const Network& network)
  {
    // With few gaps between the ids, although nothing here needs that any more: some searches start
    // in another way from links in this form, and would find other modules in these networks
    const auto& nodes = network.nodes();
    if (nodes.empty() || nodes.maxId() / 4 >= nodes.size())
      return false;
    // Variable Markov time scales single edges, and several threads cannot share the scratch space
    return network.haveImplicitLinks() && !config.variableMarkovTime && !config.innerParallelization;
  }

  // Makes room for the edges of the leaf nodes of a tree, and fills them in
  class LeafEdgeWriter {
  public:
    LeafEdgeWriter(ModuleTree& tree, std::vector<unsigned int> outDegree, std::vector<unsigned int> inDegree)
    {
      InfoEdge* next = tree.reserveLeafEdges(outDegree, inDegree);
      m_next.reserve(outDegree.size());
      for (std::size_t i = 0; i < outDegree.size(); ++i) {
        m_next.push_back({ next, next + outDegree[i] });
        next += outDegree[i] + inDegree[i];
      }
    }

    void add(unsigned int source, unsigned int target, double flow)
    {
      *m_next[source].out++ = { target, flow };
      *m_next[target].in++ = { source, flow };
    }

  private:
    // Where the next edge of a node goes
    struct Next {
      InfoEdge* out;
      InfoEdge* in;
    };
    std::vector<Next> m_next;
  };

  void addLeafEdges(ModuleTree& tree, const Network& network, const NetworkFlow& flow, LinkStatistics links)
  {
    // Self-links are left out, as they don't change the enter and exit flow of any module
    LeafEdgeWriter edges(tree, std::move(links.outDegree), std::move(links.inDegree));
    flow.forEachCodedLink(network, [&](unsigned int source, unsigned int target, double linkFlow) {
      if (source != target)
        edges.add(source, target, linkFlow);
    });
  }

  void describeNetwork(const Config& config, const Network& network)
  {
    Console::detail(1, "build internal network with {} nodes and {} links", network.numNodes(), network.numLinks());
    if (!network.metaData().empty())
      Console::detail(1, "with {} meta-data records in {} dimensions", network.metaData().size(), config.numMetaDataDimensions);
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
    // notFound if it is not cloned
    unsigned int ofChild(unsigned int childIndex) const noexcept { return m_indices.empty() ? childIndex : m_indices[childIndex]; }
    bool isCloned(unsigned int childIndex) const noexcept { return ofChild(childIndex) != NodeIndexTable::notFound; }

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

  std::vector<bool> listLinkedChildren(const PartitionTree& tree, const InfoNode& parent)
  {
    std::vector<bool> isLinked;
    isLinked.reserve(parent.childDegree());
    for (const InfoNode& node : parent)
      isLinked.push_back(tree.degree(node) != 0);
    return isLinked;
  }

  // Let the edges between the children lead to the numbers that their clones get
  void numberAsClones(InfoNode& parent, const CloneIndices& cloneIndices)
  {
    std::vector<InfoNode*> cloned;
    cloned.reserve(cloneIndices.numClones());
    unsigned int childIndex = 0;
    for (InfoNode& node : parent) {
      if (cloneIndices.isCloned(childIndex++))
        cloned.push_back(&node);
    }
    ModuleTree::numberNodes(cloned);
  }

  // Lets the clones read the edges of the children they are made from
  void shareEdges(const ModuleTree& tree, const InfoNode& parent, const CloneIndices& cloneIndices)
  {
    unsigned int childIndex = 0;
    for (const InfoNode& node : parent) {
      const unsigned int clone = cloneIndices.ofChild(childIndex++);
      if (clone != NodeIndexTable::notFound)
        tree.leafNodes()[clone]->shareEdgesOf(node);
    }
  }

  InnerLinks findInnerLinks(const PartitionTree& tree, InfoNode& parent, const CloneIndices& cloneIndices)
  {
    // Whether a link stays within the parent is decided from the children of the parent, and not
    // from the parent of the neighbour. In the recursive tree, the task that owns a neighbouring
    // module moves its nodes to other modules at the same time, so to read that is a data race.
    const NodeIndexTable children(parent);

    InnerLinks links;
    links.outDegree.assign(cloneIndices.numClones(), 0);
    links.inDegree.assign(cloneIndices.numClones(), 0);
    EdgeScratch edgeScratch;
    unsigned int childIndex = 0;
    for (InfoNode& node : parent) {
      const unsigned int source = cloneIndices.ofChild(childIndex++);
      for (const InfoEdge& edge : tree.outEdges(node, edgeScratch)) {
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

  // Stores the links that findInnerLinks() found as edges between the clones
  void addInnerEdges(ModuleTree& tree, const PartitionTree& source, InfoNode& parent, const CloneIndices& cloneIndices, InnerLinks links)
  {
    LeafEdgeWriter edges(tree, std::move(links.outDegree), std::move(links.inDegree));
    EdgeScratch edgeScratch;
    auto target = links.targets.cbegin();
    unsigned int childIndex = 0;
    for (InfoNode& node : parent) {
      const unsigned int clone = cloneIndices.ofChild(childIndex++);
      for (const InfoEdge& edge : source.outEdges(node, edgeScratch)) {
        if (*target != NodeIndexTable::notFound)
          edges.add(clone, *target, edge.flow());
        ++target;
      }
    }
  }

  // Modules have no ids, and are known by their numbers
  bool haveIds(const InfoNode& parent)
  {
    return std::all_of(parent.begin(), parent.end(), [](const InfoNode& node) { return node.isLeaf(); });
  }

  // Gathers what the tree of the clones has beside its leaf nodes, as they are made
  class LeafDataOfClones {
  public:
    LeafDataOfClones(const ModuleTree& source, unsigned int numClones, bool haveIds, bool haveTeleportFlow)
        : m_source(source), m_haveIds(haveIds), m_haveTeleportFlow(haveTeleportFlow)
    {
      m_ids.reset(numClones);
      if (haveTeleportFlow)
        m_teleportFlow.reserve(numClones);
      if (source.leafData().memoryTeleportation() != nullptr)
        m_states.reserve(numClones);
    }

    void addCloneOf(const InfoNode& node)
    {
      if (m_haveTeleportFlow)
        m_teleportFlow.push_back(m_source.teleportFlow(node));
      if (m_haveIds)
        m_ids.add(m_source.leafIds().stateId(node.number), m_source.leafIds().physicalId(node.number), m_source.leafIds().layerId(node.number));
      if (m_source.leafData().memoryTeleportation() != nullptr)
        m_states.push_back(node.isModule() ? 0 : m_source.leafData().stateOf(node.number)); // A module has its parts instead
    }

    void moveTo(LeafData& leafData)
    {
      if (m_haveIds)
        leafData.setIds(std::move(m_ids));
      if (m_haveTeleportFlow)
        leafData.setTeleportFlow(std::move(m_teleportFlow));
      leafData.setMemoryTeleportation(m_source.leafData().memoryTeleportation());
      leafData.setStates(std::move(m_states));
    }

  private:
    const ModuleTree& m_source;
    bool m_haveIds;
    bool m_haveTeleportFlow;
    LeafIds m_ids;
    std::vector<TeleportFlow> m_teleportFlow;
    std::vector<unsigned int> m_states;
  };

  // Gives the clone of a node, which has its flow, the rest of what the node has but its edges
  void copyObjectiveData(ModuleTree& tree, InfoNode& clone, const ModuleTree& source, const InfoNode& node)
  {
    // Hard modules are the leaf nodes of their tree but have no ids to find their physical nodes by,
    // so the copy is a module as well. A module has its own teleportation.
    if (node.isLeaf() && !node.physicalNodes().empty()) {
      clone.ensurePhysicalNodes() = node.physicalNodes();
      clone.ensureTeleport() = node.teleport();
    }
    const ObjectiveExtras& extras = source.extras(node);
    if (!extras.empty())
      tree.ensureExtras(clone) = extras;
  }

  void cloneAsRoot(ModuleTree& tree, InfoNode& parent)
  {
    tree.root().setOwner(parent);
    tree.root().data = parent.data;
    tree.root().ensureTeleport() = parent.teleport();
  }

  // Makes the leaf nodes, without their edges, and gives each child its index among the children
  void cloneChildren(PartitionTree& tree, const PartitionTree& source, InfoNode& parent, const CloneIndices& cloneIndices)
  {
    Console::detail(1, "generate sub network with {} nodes", cloneIndices.numClones());

    ModuleTree& clones = tree.moduleTree();
    clones.reserveLeafNodes(cloneIndices.numClones());
    LeafDataOfClones leafData(source.moduleTree(), cloneIndices.numClones(), haveIds(parent), tree.objective().usesTeleportFlow());
    unsigned int childIndex = 0;
    for (InfoNode& node : parent) {
      node.index = childIndex;
      if (!cloneIndices.isCloned(childIndex++))
        continue;
      InfoNode& clone = clones.addLeafNode(node);
      copyObjectiveData(clones, clone, source.moduleTree(), node);
      leafData.addCloneOf(node);
    }
    leafData.moveTo(clones.leafData());
  }
} // namespace

void PartitionTree::makeLeafNodes(const Network& network, const NetworkFlow& flow, LinkStatistics links, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  m_tree.clear();
  describeNetwork(m_config, network);

  addNodes(network, flow);
  m_tree.leafData().setIds(idsOf(network));
  if (objective().usesTeleportFlow())
    m_tree.leafData().setTeleportFlow(teleportFlowOf(flow, network.numNodes()));

  describeMarkovTime(m_config);
  setNetworkProperties(network, links.entropy);
  links.entropy = std::vector<double>(); // The edges need the memory

  if (!readsEdgesElsewhere(network, flow, std::move(leafLevel)))
    addLeafEdges(m_tree, network, flow, std::move(links));
}

void PartitionTree::makeLeafNodes(const Network& network, const NetworkFlow& flow, const PartitionTree& other, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  m_tree.clear();
  addNodes(network, flow);
  m_tree.leafData().shareNetworkData(other.m_tree.leafData());
  m_network = other.m_network;
  if (!readsEdgesElsewhere(network, flow, std::move(leafLevel)))
    m_tree.shareLeafEdges(other.m_tree);
}

bool PartitionTree::readsEdgesElsewhere(const Network& network, const NetworkFlow& flow, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  m_isFromFactoredLinks = false;
  if (leafLevel != nullptr && !objective().readsLeafEdges()) {
    m_tree.useLeafLevelEdges(std::move(leafLevel));
    return true;
  }
  if (!objective().readsLeafEdges() && canUseVirtualLeafEdges(m_config, network)) {
    Console::detail(1, "reading the links between state nodes from their factored form");
    m_tree.useVirtualLeafEdges(network.sharedImplicitLinks(), flow.factoredLinks, m_config.markovTime);
    m_isFromFactoredLinks = true;
    return true;
  }

  return false;
}

void PartitionTree::addTeleportFlow(const NetworkFlow& flow)
{
  if (objective().usesTeleportFlow())
    return;
  m_tree.leafData().setTeleportFlow(teleportFlowOf(flow, numLeafNodes()));
  sumTeleportFlow(*this);
}

void PartitionTree::addNodes(const Network& network, const NetworkFlow& flow)
{
  m_tree.reserveLeafNodes(network.numNodes());
  const bool haveGroups = haveFlowInGroups(flow);
  const bool haveLayers = haveGroups && flow.teleportsWithinLayers;
  if (haveGroups)
    m_tree.leafData().setMemoryTeleportation(flow.memoryTeleportation);
  double sumNodeFlow = 0.0;
  double sumTeleFlow = 0.0;

  std::size_t index = 0;
  for (const auto& networkNode : network.nodes()) {
    const auto nodeFlow = flow.node(index++);
    InfoNode& node = m_tree.addLeafNode(NodeFlow(nodeFlow.flow));
    node.data.exitFlow = nodeFlow.exitFlow;
    node.data.enterFlow = nodeFlow.enterFlow;
    if (haveLayers)
      m_tree.ensureExtras(node).layerTeleFlowData.emplace_back(networkNode.second.layerId, nodeFlow.teleportFlow, nodeFlow.teleportWeight);
    sumNodeFlow += node.data.flow;
    if (!flow.teleportsInGroups())
      sumTeleFlow += nodeFlow.teleportFlow;
  }
  root().data.flow = sumNodeFlow;
  root().ensureTeleport().teleportFlow = sumTeleFlow;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);
}

void PartitionTree::setNetworkProperties(const Network& network, const std::vector<double>& linkEntropy)
{
  m_network = {};
  m_network.haveLinks = network.numLinks() != 0;
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    const double nodeFlow = leafNodes()[i]->data.flow;
    m_network.entropyRate += nodeFlow * linkEntropy[i];
    m_network.maxEntropy = std::max(m_network.maxEntropy, linkEntropy[i]);
    m_network.maxFlow = std::max(m_network.maxFlow, nodeFlow);
  }
}

void PartitionTree::makeLeafNodes(const PartitionTree& source, InfoNode& parent, bool onlyLinkedNodes)
{
  cloneAsRoot(m_tree, parent);
  m_isFromFactoredLinks = source.m_isFromFactoredLinks && haveIds(parent);
  const CloneIndices cloneIndices(parent, onlyLinkedNodes ? listLinkedChildren(source, parent) : std::vector<bool>());

  // The top modules have edges to each other only, so the copies can have the same ones
  if (parent.isRoot() && source.m_tree.lendsModuleEdges()) {
    numberAsClones(parent, cloneIndices);
    cloneChildren(*this, source, parent, cloneIndices);
    shareEdges(m_tree, parent, cloneIndices);
  } else {
    InnerLinks links = findInnerLinks(source, parent, cloneIndices);
    cloneChildren(*this, source, parent, cloneIndices);
    addInnerEdges(m_tree, source, parent, cloneIndices, std::move(links));
  }
}

} // namespace infomap
