/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionTree.h"
#include "SearchLog.h"
#include "TreeFlow.h"
#include "../network/LinkStatistics.h"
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

  TeleportFlow teleportFlowOf(const StateNetwork::StateNode& node)
  {
    TeleportFlow teleport;
    teleport.teleportFlow = node.teleportsInGroups ? 0.0 : node.teleFlow;
    teleport.teleportWeight = node.teleportWeight;
    return teleport;
  }

  std::vector<TeleportFlow> teleportFlowOf(const Network& network)
  {
    std::vector<TeleportFlow> teleportFlow;
    teleportFlow.reserve(network.numNodes());
    for (const auto& node : network.nodes())
      teleportFlow.push_back(teleportFlowOf(node.second));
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
  bool teleportsInGroups(const Network& network)
  {
    return std::any_of(network.nodes().begin(), network.nodes().end(), [](const auto& node) {
      return node.second.teleportsInGroups && node.second.teleFlow > 0;
    });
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

  void addLeafEdges(ModuleTree& tree, const Network& network, LinkStatistics links)
  {
    // Self-links are left out, as they don't change the enter and exit flow of any module
    LeafEdgeWriter edges(tree, std::move(links.outDegree), std::move(links.inDegree));
    network.forEachCodedLink([&](unsigned int source, unsigned int target, double flow) {
      if (source != target)
        edges.add(source, target, flow);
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
      if (cloneIndices.ofChild(childIndex++) != NodeIndexTable::notFound)
        cloned.push_back(&node);
    }
    ModuleTree::numberNodes(cloned);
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
} // namespace

void PartitionTree::makeLeafNodes(const Network& network, LinkStatistics links, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  m_tree.clear();
  Console::detail(1, "build internal network with {} nodes and {} links", network.numNodes(), network.numLinks());
  if (!network.metaData().empty())
    Console::detail(1, "with {} meta-data records in {} dimensions", network.metaData().size(), m_config.numMetaDataDimensions);

  addNodes(network);
  m_tree.leafData().setIds(idsOf(network));
  if (objective().usesTeleportFlow())
    m_tree.leafData().setTeleportFlow(teleportFlowOf(network));

  describeMarkovTime(m_config);
  m_network = {};
  m_network.haveLinks = network.numLinks() != 0;
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    const double flow = leafNodes()[i]->data.flow;
    m_network.entropyRate += flow * links.entropy[i];
    m_network.maxEntropy = std::max(m_network.maxEntropy, links.entropy[i]);
    m_network.maxFlow = std::max(m_network.maxFlow, flow);
  }

  links.entropy = std::vector<double>(); // The edges need the memory

  if (!readsEdgesElsewhere(network, std::move(leafLevel)))
    addLeafEdges(m_tree, network, std::move(links));
}

void PartitionTree::makeLeafNodes(const Network& network, const PartitionTree& other, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  m_tree.clear();
  addNodes(network);
  m_tree.leafData().shareNetworkData(other.m_tree.leafData());
  m_network = other.m_network;
  if (!readsEdgesElsewhere(network, std::move(leafLevel)))
    m_tree.shareLeafEdges(other.m_tree);
}

bool PartitionTree::readsEdgesElsewhere(const Network& network, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  m_isFromFactoredLinks = false;
  if (leafLevel != nullptr && !objective().readsLeafEdges()) {
    m_tree.useLeafLevelEdges(std::move(leafLevel));
    return true;
  }
  if (!objective().readsLeafEdges() && canUseVirtualLeafEdges(m_config, network)) {
    Console::detail(1, "reading the links between state nodes from their factored form");
    m_tree.useVirtualLeafEdges(network.sharedImplicitLinks(), m_config.markovTime);
    m_isFromFactoredLinks = true;
    return true;
  }

  return false;
}

void PartitionTree::addTeleportFlow(const Network& network)
{
  if (objective().usesTeleportFlow())
    return;
  m_tree.leafData().setTeleportFlow(teleportFlowOf(network));
  sumTeleportFlow(*this);
}

void PartitionTree::addNodes(const Network& network)
{
  m_tree.reserveLeafNodes(network.numNodes());
  const bool haveGroups = m_config.teleportsInGroups() && teleportsInGroups(network);
  const bool haveLayers = haveGroups && m_config.isRegularizedMultilayerFlow();
  if (haveGroups && m_config.isRegularizedMemoryFlow())
    m_tree.leafData().setMemoryTeleportation(network.memoryTeleportation());
  double sumNodeFlow = 0.0;
  double sumTeleFlow = 0.0;

  for (const auto& nodeIt : network.nodes()) {
    const auto& networkNode = nodeIt.second;
    InfoNode& node = m_tree.addLeafNode(networkNode.flow);
    node.data.exitFlow = networkNode.exitFlow;
    node.data.enterFlow = networkNode.enterFlow;
    if (haveLayers)
      m_tree.ensureExtras(node).layerTeleFlowData.emplace_back(networkNode.layerId, networkNode.teleFlow, networkNode.teleportWeight);
    sumNodeFlow += node.data.flow;
    sumTeleFlow += teleportFlowOf(networkNode).teleportFlow;
  }
  root().data.flow = sumNodeFlow;
  root().ensureTeleport().teleportFlow = sumTeleFlow;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);
}

void PartitionTree::makeLeafNodes(const PartitionTree& source, InfoNode& parent, bool onlyLinkedNodes)
{
  root().setOwner(parent);
  root().data = parent.data;
  root().ensureTeleport() = parent.teleport();

  const CloneIndices cloneIndices(parent, onlyLinkedNodes ? listLinkedChildren(source, parent) : std::vector<bool>());
  // The top modules have edges to each other only, so the copies can have the same ones
  const bool readsEdgesOfSource = parent.isRoot() && source.m_tree.lendsModuleEdges();
  InnerLinks links;
  if (readsEdgesOfSource)
    numberAsClones(parent, cloneIndices);
  else
    links = findInnerLinks(source, parent, cloneIndices);
  Console::detail(1, "generate sub network with {} nodes", cloneIndices.numClones());

  m_tree.reserveLeafNodes(cloneIndices.numClones());
  // Modules have no ids, and are known by their numbers
  const bool haveIds = std::all_of(parent.begin(), parent.end(), [](const InfoNode& node) { return node.isLeaf(); });
  m_isFromFactoredLinks = haveIds && source.m_isFromFactoredLinks;
  LeafIds ids;
  ids.reset(cloneIndices.numClones());
  std::vector<TeleportFlow> teleportFlow;
  if (objective().usesTeleportFlow())
    teleportFlow.reserve(cloneIndices.numClones());
  const LeafData& leafDataOfSource = source.m_tree.leafData();
  const bool haveStates = leafDataOfSource.memoryTeleportation() != nullptr;
  std::vector<unsigned int> states;
  if (haveStates)
    states.reserve(cloneIndices.numClones());
  unsigned int childIndex = 0;
  for (InfoNode& node : parent) {
    node.index = childIndex;
    if (cloneIndices.ofChild(childIndex++) == NodeIndexTable::notFound)
      continue;
    InfoNode& leafNode = m_tree.addLeafNode(node);
    if (readsEdgesOfSource)
      leafNode.shareEdgesOf(node);
    // Hard modules are the leaf nodes of their tree but have no ids to find their physical nodes by,
    // so the copy is a module as well. A module has its own teleportation.
    if (node.isLeaf() && !node.physicalNodes().empty()) {
      leafNode.ensurePhysicalNodes() = node.physicalNodes();
      leafNode.ensureTeleport() = node.teleport();
    }
    if (objective().usesTeleportFlow())
      teleportFlow.push_back(source.m_tree.teleportFlow(node));
    const ObjectiveExtras& extras = source.m_tree.extras(node);
    if (!extras.empty())
      m_tree.ensureExtras(leafNode) = extras;
    if (haveStates)
      states.push_back(node.isModule() ? 0 : leafDataOfSource.stateOf(node.number)); // A module has its parts instead
    if (haveIds)
      ids.add(source.leafIds().stateId(node.number), source.leafIds().physicalId(node.number), source.leafIds().layerId(node.number));
  }
  if (haveIds)
    m_tree.leafData().setIds(std::move(ids));
  m_tree.leafData().setMemoryTeleportation(leafDataOfSource.memoryTeleportation());
  m_tree.leafData().setStates(std::move(states));
  if (objective().usesTeleportFlow())
    m_tree.leafData().setTeleportFlow(std::move(teleportFlow));
  if (readsEdgesOfSource)
    return;
  LeafEdgeWriter edges(m_tree, std::move(links.outDegree), std::move(links.inDegree));
  EdgeScratch edgeScratch;
  auto target = links.targets.cbegin();
  childIndex = 0;
  for (InfoNode& node : parent) {
    const unsigned int clone = cloneIndices.ofChild(childIndex++);
    for (const InfoEdge& edge : source.outEdges(node, edgeScratch)) {
      if (*target != NodeIndexTable::notFound)
        edges.add(clone, *target, edge.flow());
      ++target;
    }
  }
}

} // namespace infomap
