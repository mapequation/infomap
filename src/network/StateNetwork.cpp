/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "StateNetwork.h"
#include "../config/Config.h"
#include "../utils/format.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace infomap {

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(const StateNode& node)
{
  m_source.addOther();
  // Built links hold each node by its index among the nodes they are built for, and a new
  // node moves those indexes. So the links go back to what they are built from, and the
  // factored form to links of its own, for the next finalize to build them for the nodes
  // there are then. This comes before the node is added: it can move the nodes in memory,
  // and it throws when the links are too many to list.
  if (m_links.isBuilt() && m_nodes.find(node.id) == m_nodes.end()) {
    m_links.reopen();
  }
  // Also before the node is added: to walk the nodes can move them, and ret with them.
  if (m_physNodesAreReleased && m_nodes.find(node.id) == m_nodes.end()) {
    restorePhysicalNodes();
  }
  auto ret = m_nodes.emplace(node.id, node);
  if (ret.second) {
    m_knownNodeIds.insert(node.id, m_nodes.size());
    // If state node didn't exist, also create the associated physical node
    addPhysicalNode(node.physicalId);
    if (node.id != node.physicalId) {
      m_input.haveMemory = true;
    }
  }
  return ret;
}

void StateNetwork::KnownIds::insert(unsigned int id, std::size_t numKnown)
{
  if (id < bits.size()) {
    bits[id] = true;
    return;
  }
  // Grow by doubling, but keep the bitmap within 64 bits per known id (plus a
  // floor), so a few large ids don't allocate a bitmap out of proportion.
  const std::size_t limit = 64 * (numKnown + 1024);
  if (id >= limit) {
    return;
  }
  const std::size_t newSize = std::min(limit, std::max<std::size_t>(static_cast<std::size_t>(id) + 1, 2 * bits.size()));
  bits.resize(newSize, false);
  bits[id] = true;
}

void StateNetwork::addNodeIfNew(unsigned int id)
{
  if (m_knownNodeIds.contains(id)) {
    return;
  }
  if (!addNode(id).second) {
    m_knownNodeIds.insert(id, m_nodes.size()); // known before, but its id didn't fit the bitmap then
  }
}

void StateNetwork::addPhysicalNodeIfNew(unsigned int physId)
{
  if (!m_knownPhysIds.contains(physId)) {
    addPhysicalNode(physId);
  }
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(unsigned int id, unsigned int physId)
{
  m_input.askedForHigherOrder = true;
  return addStateNode(StateNode(id, physId));
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(unsigned int id, unsigned int physId, std::string name)
{
  m_input.askedForHigherOrder = true;
  return addStateNode(StateNode(id, physId, std::move(name)));
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(unsigned int id, unsigned int physId, double weight)
{
  return addStateNode(id, physId, std::string(), weight);
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(unsigned int id, unsigned int physId, std::string name, double weight)
{
  auto ret = addStateNode(id, physId, std::move(name));
  ret.first->second.weight = weight;
  m_input.haveStateNodeWeights = true;
  return ret;
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addNode(unsigned int id)
{
  return addStateNode(StateNode(id));
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addNode(unsigned int id, double weight)
{
  auto ret = addNode(id);
  auto& node = ret.first->second;
  node.weight = weight;
  return ret;
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addNode(unsigned int id, std::string name)
{
  m_names.emplace(id).first->second = std::move(name);
  return addNode(id);
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addNode(unsigned int id, std::string name, double weight)
{
  m_names.emplace(id).first->second = std::move(name);
  return addNode(id, weight);
}

StateNetwork::PhysNode& StateNetwork::addPhysicalNode(unsigned int physId)
{
  m_source.addOther();
  if (m_physNodesAreReleased) {
    restorePhysicalNodes();
  }
  auto result = m_physNodes.emplace(physId, PhysNode(physId));
  if (result.second) {
    ++m_numPhysicalNodesFound; // count uniques so numPhysicalNodes() survives a freed map
  }
  m_knownPhysIds.insert(physId, m_physNodes.size());
  auto& physNode = result.first->second;
  physNode.physId = physId;
  return physNode;
}

void StateNetwork::addUnobservedStates()
{
  finalizeLinks();
  std::vector<bool> hasLinks(m_nodes.size(), false);
  m_links.forEach([&](unsigned int source, unsigned int target, double, double) {
    hasLinks[source] = hasLinks[target] = true;
  });
  forEachMemoryLink([&](unsigned int, unsigned int target) { hasLinks[target] = true; });
  std::map<unsigned int, bool> hasUnobservedState; // By physical node
  std::size_t index = 0;
  for (const auto& node : m_nodes)
    hasUnobservedState[node.second.physicalId] |= !hasLinks[index++];

  std::vector<unsigned int> ids;
  for (const auto& physicalNode : hasUnobservedState) {
    if (physicalNode.second)
      continue;
    if (m_nodes.maxId() == std::numeric_limits<unsigned int>::max())
      throw std::runtime_error("The regularized flow adds a state to each physical node of a memory network, but there are no state ids left after the largest one. Use smaller state ids.");
    StateNode state(m_nodes.maxId() + 1, physicalNode.first);
    state.weight = 0.0; // It takes no part in a later run without the prior
    m_nodes.emplace(state.id, state);
    m_knownNodeIds.insert(state.id, m_nodes.size());
    ids.push_back(state.id);
  }
  m_links.addNodesWithoutLinks(ids);
}

void StateNetwork::releasePhysicalNodes()
{
  m_physNodes.clear();
  m_knownPhysIds.clear();
  m_physNodesAreReleased = true;
}

void StateNetwork::restorePhysicalNodes()
{
  for (const auto& it : m_nodes) {
    const auto physId = it.second.physicalId;
    m_physNodes.emplace(physId, PhysNode(physId));
    m_knownPhysIds.insert(physId, m_physNodes.size());
  }
  m_numPhysicalNodesFound = static_cast<unsigned int>(m_physNodes.size());
  m_physNodesAreReleased = false;
}

StateNetwork::PhysNode& StateNetwork::addPhysicalNode(unsigned int physId, double weight)
{
  auto& physNode = addPhysicalNode(physId);
  physNode.weight = weight;
  physNode.hasWeight = true;
  return physNode;
}

StateNetwork::PhysNode& StateNetwork::addPhysicalNode(unsigned int physId, const std::string& name)
{
  auto& physNode = addPhysicalNode(physId);
  m_names.emplace(physId).first->second = name;
  return physNode;
}

StateNetwork::PhysNode& StateNetwork::addPhysicalNode(unsigned int physId, double weight, const std::string& name)
{
  auto& physNode = addPhysicalNode(physId);
  physNode.weight = weight;
  physNode.hasWeight = true;
  m_names.emplace(physId).first->second = name;
  return physNode;
}

std::pair<IdMap<std::string>::iterator, bool> StateNetwork::addName(unsigned int id, const std::string& name)
{
  m_source.addOther();
  return m_names.emplace(id, name);
}

bool StateNetwork::addLink(unsigned int sourceId, unsigned int targetId, double weight)
{
  m_source.addOther();
  m_input.haveStateLinks = true;
  // Every link comes this way, from a file as well as from the bindings
  requireLinkWeight(sourceId, targetId, weight);

  if (weight < m_weightThreshold || weight == 0) {
    m_links.countIgnored(weight);
    if (weight == 0 && m_input.haveMemory)
      m_memoryLinks.emplace_back(sourceId, targetId);
    return false;
  }
  if (sourceId == targetId && m_skipSelfLinks) {
    m_links.countSkippedSelfLink(weight);
    return false;
  }

  addNodeIfNew(sourceId);
  addNodeIfNew(targetId);
  return m_links.add(sourceId, targetId, weight);
}

bool StateNetwork::addLink(unsigned int sourceId, unsigned int targetId, unsigned long weight)
{
  return addLink(sourceId, targetId, static_cast<double>(weight));
}

bool StateNetwork::removeLink(unsigned int sourceId, unsigned int targetId)
{
  m_source.addOther();
  m_input.haveStateLinks = true;
  if (!m_links.isEditable()) {
    m_links.listFactoredLinks();
    ensureFinalized();
  }
  return m_links.remove(sourceId, targetId);
}

void StateNetwork::clearLinks()
{
  m_links.release();
  m_memoryLinks.clear();
  m_nodeMarkovTimes.clear();
}

void StateNetwork::clearNodes()
{
  m_nodes.clear();
  m_physNodes.clear();
  m_knownNodeIds.clear();
  m_knownPhysIds.clear();
  m_teleportGroups = TeleportGroups();
}

void StateNetwork::clear()
{
  m_nodes.clear();
  m_knownNodeIds.clear();
  m_links.clear();
  m_memoryLinks.clear();
  m_physNodes.clear();
  m_knownPhysIds.clear();
  m_names.clear();
  m_source.clear();

  m_input = InputTraits();
  m_flowConvergence = FlowConvergence();
  m_nodeMarkovTimes.clear();
  m_teleportGroups = TeleportGroups();
  m_numPhysicalNodesFound = 0;
  m_physNodesAreReleased = false;
  m_bipartiteStartId = 0;
  m_interLayerPriorWeight = 0.0;
  m_layers.clear();
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNodeWithAutogeneratedId(unsigned int physId)
{
  unsigned int stateId = m_nodes.empty() ? 0 : m_nodes.maxId() + 1;
  return addStateNode(stateId, physId);
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNodeWithDeterministicId(unsigned int physId, unsigned int layerId, unsigned int numLayersLog2)
{
  // The shift has to fit in 32 bits. Only layerId was checked (Network.cpp), so a
  // physical id at or above this bound wrapped and produced a state id already
  // taken by a smaller id in the same layer -- 2147483748 << 2 is 400, and so is
  // 100 << 2. Network::addMultilayerNode then aliased the second physical node
  // onto the first, so a node disappeared from the partition and every flow moved,
  // at exit 0 with no warning. With --matchable-multilayer-ids 2 the safe range is
  // only [0, 2^30), which ordinary ids can exceed.
  const unsigned int shift = numLayersLog2 + 1;
  // Its own error: with shift >= 32 the bound below is 0, so every id would be
  // reported as "must be below 0", which describes neither the cause nor a fix.
  // Config::adaptDefaults rejects a largest-layer-id this big, but a caller that
  // builds a Network directly never goes through it.
  if (shift >= 32) {
    const unsigned int maxLargestLayerId = Config::maxMatchableMultilayerIds;
    throw std::runtime_error(fmt::format(FMT_STRING("Matchable multilayer ids need to shift the physical id left by {} bits, which does not fit a 32-bit id. Reduce the largest layer id to at most {}."), shift, maxLargestLayerId));
  }

  const unsigned int maxPhysId = 1u << (32 - shift);
  if (physId >= maxPhysId) {
    throw std::runtime_error(fmt::format(FMT_STRING("Physical node id {} is too large for matchable multilayer ids: the id is shifted left by {} bits to make room for the layer, so ids must be below {}. Use smaller physical ids, or drop --matchable-multilayer-ids."), physId, shift, maxPhysId));
  }

  unsigned int stateId = physId << shift | layerId;
  return addStateNode(stateId, physId);
}

unsigned int StateNetwork::indexOfId(unsigned int id) const
{
  // The id has to be that of a node, as the index of any other id can be out of range
  const auto& ids = m_links.nodeIds();
  return static_cast<unsigned int>(std::lower_bound(ids.begin(), ids.end(), id) - ids.begin());
}

// --- Links ---

void StateNetwork::finalizeLinks()
{
  if (m_links.isBuilt())
    return;
  m_links.build(sortedNodeIds());
  compactNodes();
  m_nodeMarkovTimes.clear(); // They are of the nodes there were
}

void StateNetwork::setNodeMarkovTimes(std::vector<double> markovTimes, bool isUndirected)
{
  m_nodeMarkovTimes = std::move(markovTimes);
  m_linksTakeSmallerMarkovTime = isUndirected;
}

void StateNetwork::setImplicitLinks(std::unique_ptr<ImplicitLinks::Build> build, unsigned long long numLinks, unsigned int numSelfLinks)
{
  m_links.setFactored(std::move(build), numLinks, numSelfLinks, sortedNodeIds());
  compactNodes();
}

void StateNetwork::compactNodes()
{
  m_nodes.compact();
  m_physNodes.compact();
  m_names.compact();
}

std::vector<unsigned int> StateNetwork::sortedNodeIds() const
{
  std::vector<unsigned int> ids;
  ids.reserve(m_nodes.size());
  for (const auto& node : m_nodes)
    ids.push_back(node.first);
  return ids;
}

void StateNetwork::useUndirectedLinkView(bool undirected)
{
  if (undirected) {
    m_links.listFactoredLinks();
    ensureFinalized();
  }
  m_links.setUndirectedView(undirected);
}

double StateNetwork::sumLinkFlow() const
{
  ensureFinalized();
  return m_links.sumFlow();
}

const StateLinks::Totals& StateNetwork::mergedTotals() const
{
  if (!m_links.isEditable())
    ensureFinalized();
  return m_links.totals();
}

unsigned int StateNetwork::numAggregatedLinks() const { return mergedTotals().numAggregatedLinks; }
unsigned int StateNetwork::numLinks() const { return mergedTotals().numLinks; }
unsigned int StateNetwork::numSelfLinks() const { return mergedTotals().numSelfLinks; }
double StateNetwork::sumLinkWeight() const { return m_links.totals().sumLinkWeight; }
double StateNetwork::sumSelfLinkWeight() const { return m_links.totals().sumSelfLinkWeight; }

std::map<unsigned int, double>& StateNetwork::outWeights()
{
  if (!m_links.isEditable())
    ensureFinalized();
  return m_links.outWeights();
}

} // namespace infomap
