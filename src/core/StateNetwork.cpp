/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "StateNetwork.h"
#include "../io/RowBuffer.h"
#include "../utils/FlowCalculator.h"
#include "../utils/Log.h"
#include "../utils/format.h"
#include "../io/SafeFile.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <stdexcept>
#include <utility>

namespace infomap {

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(const StateNode& node)
{
  // Built links hold each node by its index among the nodes they are built for, and a new
  // node moves those indexes. So the links go back to what they are built from, and the
  // factored form to links of its own, for the next finalize to build them for the nodes
  // there are then. This comes before the node is added: it can move the nodes in memory,
  // and it throws when the links are too many to list.
  if ((m_linksFinalized || m_implicitLinks) && m_nodes.find(node.id) == m_nodes.end()) {
    reopenLinks();
  }
  auto ret = m_nodes.emplace(node.id, node);
  if (ret.second) {
    m_knownNodeIds.insert(node.id, m_nodes.size());
    // If state node didn't exist, also create the associated physical node
    addPhysicalNode(node.physicalId);
    if (node.id != node.physicalId) {
      m_haveMemoryInput = true;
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
  m_higherOrderInputMethodCalled = true;
  return addStateNode(StateNode(id, physId));
}

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(unsigned int id, unsigned int physId, std::string name)
{
  m_higherOrderInputMethodCalled = true;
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
  m_haveStateNodeWeights = true;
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
  auto result = m_physNodes.emplace(physId, PhysNode(physId));
  if (result.second) {
    ++m_numPhysicalNodesFound; // count uniques so numPhysicalNodes() survives a freed map
  }
  m_knownPhysIds.insert(physId, m_physNodes.size());
  auto& physNode = result.first->second;
  physNode.physId = physId;
  return physNode;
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
  return m_names.emplace(id, name);
}

bool StateNetwork::addLink(unsigned int sourceId, unsigned int targetId, double weight)
{
  // Reject ill-defined weights at ingestion. Link weights feed a flow
  // distribution, so negative, NaN and infinite values are never valid for the
  // map equation -- without this guard the engine silently computes a
  // meaningless result. Zero is well-defined (no flow) and stays allowed; it is
  // filtered by the weight threshold below. This is the single funnel for the
  // in-memory API, file parsing and multilayer expansion, so the language
  // bindings (R, JS, native CLI) no longer need to re-implement the check.
  if (!std::isfinite(weight) || weight < 0) {
    throw std::invalid_argument(
        fmt::format(FMT_STRING("Link weight must be finite and non-negative, got {} for link ({}, {})"), weight, sourceId, targetId));
  }

  // weight is finite and >= 0 past the guard above, so this drops zero-weight
  // links (no flow) and anything below the configured threshold.
  if (weight < m_config.weightThreshold || weight == 0) {
    ++m_totals.numLinksIgnored;
    m_totals.linkWeightIgnored += weight;
    return false;
  }
  m_totals.linkWeightAdded += weight;

  if (sourceId == targetId) {
    ++m_totals.numSelfLinksFound;
    if (m_config.noSelfLinks) {
      return false;
    }
    ++m_totals.numSelfLinks;
    m_totals.sumSelfLinkWeight += weight;
  }

  addNodeIfNew(sourceId);
  addNodeIfNew(targetId);

  m_totals.sumLinkWeight += weight;

  if (m_useMapBuild) {
    return addLinkToMap(sourceId, targetId, weight); // mode B (multilayer)
  }

  // mode A (first-order): deferred storage -- append now, aggregate in
  // finalizeLinks(). New-vs-aggregated isn't known until then, so the return
  // value becomes "accepted" (passed the filters above) rather than "new unique".
  reopenLinks(); // re-entered build (e.g. accumulate=true read, addLink after run)
  m_linkBuffer.push_back({ sourceId, targetId, weight });
  return true;
}

bool StateNetwork::addLinkToMap(unsigned int sourceId, unsigned int targetId, double weight)
{
  // Mode B (multilayer): eager aggregation into the nested map, exactly as the
  // pre-CSR build did. Multilayer expansion reads this map and outWeights()
  // mid-build, so both must stay populated with the original arrival-order sums.
  reopenLinks();

  ++m_totals.numLinks;

  bool addedNewLink = true;

  // Aggregate link weights if they are defined more than once. A link a b and its opposite
  // link b a stay two links: an undirected run sums them in its view (useUndirectedLinkView).
  auto& outLinks = m_nodeLinkMap[sourceId];
  if (outLinks.empty()) {
    outLinks[targetId] = weight;
  } else {
    auto ret = outLinks.insert(std::make_pair(targetId, LinkData(weight)));
    auto& linkData = ret.first->second;
    if (!ret.second) {
      linkData.weight += weight;
      ++m_totals.numAggregatedLinks;
      --m_totals.numLinks;
      if (sourceId == targetId) {
        --m_totals.numSelfLinks; // merged into an existing self-link
      }
      addedNewLink = false;
    } else {
      linkData.weight = weight;
    }
  }
  m_outWeights[sourceId] += weight;
  return addedNewLink;
}

bool StateNetwork::addLink(unsigned int sourceId, unsigned int targetId, unsigned long weight)
{
  return addLink(sourceId, targetId, static_cast<double>(weight));
}

namespace {

  // Calls add(ids[i], columns[i]...) for each row in order, after checking that
  // every column holds one value per id.
  template <typename Add, typename... Columns>
  void addRows(const std::vector<unsigned int>& ids, Add add, const Columns&... columns)
  {
    for (std::size_t size : std::initializer_list<std::size_t> { columns.size()... }) {
      if (size != ids.size()) {
        throw std::invalid_argument(fmt::format(FMT_STRING("Every column must hold one value per id: {} ids, {} values"), ids.size(), size));
      }
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
      add(ids[i], columns[i]...);
    }
  }

} // namespace

void StateNetwork::addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights)
{
  addRows(sourceIds, [this](unsigned int sourceId, unsigned int targetId, double weight) { addLink(sourceId, targetId, weight); }, targetIds, weights);
}

void StateNetwork::addNodes(const std::vector<unsigned int>& ids)
{
  addRows(ids, [this](unsigned int id) { addNode(id); });
}

void StateNetwork::addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names)
{
  addRows(ids, [this](unsigned int id, const std::string& name) { addNode(id, name); }, names);
}

void StateNetwork::addNodes(const std::vector<unsigned int>& ids, const std::vector<double>& weights)
{
  addRows(ids, [this](unsigned int id, double weight) { addNode(id, weight); }, weights);
}

void StateNetwork::addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names, const std::vector<double>& weights)
{
  addRows(ids, [this](unsigned int id, const std::string& name, double weight) { addNode(id, name, weight); }, names, weights);
}

void StateNetwork::addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds)
{
  addRows(ids, [this](unsigned int id, unsigned int physId) { addStateNode(id, physId); }, physIds);
}

void StateNetwork::addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names)
{
  addRows(ids, [this](unsigned int id, unsigned int physId, const std::string& name) { addStateNode(id, physId, name); }, physIds, names);
}

void StateNetwork::addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<double>& weights)
{
  addRows(ids, [this](unsigned int id, unsigned int physId, double weight) { addStateNode(id, physId, weight); }, physIds, weights);
}

void StateNetwork::addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names, const std::vector<double>& weights)
{
  addRows(ids, [this](unsigned int id, unsigned int physId, const std::string& name, double weight) { addStateNode(id, physId, name, weight); }, physIds, names, weights);
}

void StateNetwork::addNames(const std::vector<unsigned int>& ids, const std::vector<std::string>& names)
{
  addRows(ids, [this](unsigned int id, const std::string& name) { addName(id, name); }, names);
}

bool StateNetwork::removeLink(unsigned int sourceId, unsigned int targetId)
{
  // removeLink operates on the nested map. For a mode-A (flat-buffer) network the
  // map is empty, so materialize it from CSR and switch to map build first;
  // otherwise this would silently no-op for ordinary/state networks.
  ensureMapBuild();
  auto itSource = m_nodeLinkMap.find(sourceId);
  if (itSource == m_nodeLinkMap.end()) {
    return false;
  }

  auto& targetMap = itSource->second;
  auto itTarget = targetMap.find(targetId);

  if (itTarget == targetMap.end()) {
    return false;
  }

  double weight = itTarget->second.weight;

  reopenLinks(); // the links were built from the map with this link counted

  targetMap.erase(itTarget);
  if (targetMap.empty()) {
    m_nodeLinkMap.erase(itSource);
  } else if (m_totals.numAggregatedLinks > 0) {
    // Guard the unsigned counter: it's 0 for networks with no aggregated
    // duplicates (per-edge occurrence counts aren't tracked, so this can't be
    // exact, but must not underflow now that numAggregatedLinks() is exposed).
    --m_totals.numAggregatedLinks;
  }

  --m_totals.numLinks;
  m_totals.sumLinkWeight -= weight;
  m_totals.linkWeightAdded -= weight;

  if (sourceId == targetId) {
    --m_totals.numSelfLinksFound;
    --m_totals.numSelfLinks;
    m_totals.sumSelfLinkWeight -= weight;
  }

  m_outWeights[sourceId] -= weight;

  return true;
}

bool StateNetwork::undirectedToDirected()
{
  // Collect links in separate data structure to not risk iterating newly added links
  if (!m_config.isUndirectedFlow()) {
    return false;
  }
  // Reads/extends the nested map; materialize it from CSR for mode-A networks
  // (no-op for the multilayer sub-networks that already build the map).
  ensureMapBuild();
  std::deque<StateLink> oppositeLinks;
  for (auto& linkIt : m_nodeLinkMap) {
    unsigned int sourceId = linkIt.first;
    const auto& subLinks = linkIt.second;
    for (auto& subIt : subLinks) {
      unsigned int targetId = subIt.first;
      if (targetId == sourceId) {
        continue; // Self-links are treated as directed on undirected networks
      }
      double weight = subIt.second.weight;
      oppositeLinks.emplace_back(targetId, sourceId, weight);
    }
  }
  for (auto& link : oppositeLinks) {
    addLink(link.source, link.target, link.weight);
  }
  return true;
}

void StateNetwork::clearLinks()
{
  // Release ALL link storage so none of it survives into the optimize phase.
  // releaseInputNetworkIfCli() calls this before runTrials().
  // vector::clear keeps capacity, so swap with empty.
  NodeLinkMap().swap(m_nodeLinkMap);
  std::vector<LinkTriple>().swap(m_linkBuffer);
  std::vector<unsigned int>().swap(m_nodeIds);
  m_links.release();
  std::map<unsigned int, double>().swap(m_outWeights);
  m_implicitLinks.reset();
  // The network counts as finalized, without links: forEachLink() yields nothing, and a
  // lazy finalize has nothing to build. The totals keep describing the links there were,
  // except that an unbuilt buffer was never merged. numLinks never counted its links, so
  // its self-link occurrences are not distinct self-links either, and keeping them would
  // make sumDegree() = 2 * numLinks() - numSelfLinks() wrap around.
  if (!m_useMapBuild && !m_linksFinalized) {
    m_totals.numSelfLinks = 0;
  }
  m_linksFinalized = true;
}

void StateNetwork::clearNodes()
{
  m_nodes.clear();
  m_physNodes.clear();
  m_knownNodeIds.clear();
  m_knownPhysIds.clear();
}

void StateNetwork::clear()
{
  m_nodes.clear();
  m_knownNodeIds.clear();
  m_keepArrivalOutWeights = false;
  std::vector<double>().swap(m_arrivalOutWeights);
  NodeLinkMap().swap(m_nodeLinkMap);
  std::vector<LinkTriple>().swap(m_linkBuffer);
  std::vector<unsigned int>().swap(m_nodeIds);
  m_links.release();
  m_implicitLinks.reset();
  m_physNodes.clear();
  m_knownPhysIds.clear();
  m_outWeights.clear();
  m_names.clear();

  m_linksFinalized = false;
  m_useMapBuild = false; // reset build mode so a reused instance defaults to mode A
  m_haveDirectedInput = false;
  m_haveMemoryInput = false;
  m_numPhysicalNodesFound = 0;
  m_totals = LinkTotals();
}

void StateNetwork::writeStateNetwork(const std::string& filename) const
{
  if (filename.empty())
    throw std::runtime_error("writeStateNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, m_config.overwriteOutput());

  outFile << "# v" << INFOMAP_VERSION << "\n"
          << "# ./Infomap " << m_config.parsedString << "\n";

  if (!m_names.empty()) {
    outFile << "*Vertices\n";
    for (auto& nameIt : m_names) {
      auto& physId = nameIt.first;
      auto& name = nameIt.second;
      outFile << physId << " \"" << name << "\"\n";
    }
  }

  outFile << "*States\n";
  outFile << "# stateId physicalId\n";
  RowBuffer rows(outFile);
  for (const auto& nodeIt : nodes()) {
    const auto& node = nodeIt.second;
    rows << node.id << " " << node.physicalId;
    // Optional name
    if (!node.name.empty())
      rows << " \"" << node.name.str() << "\"";
    rows << "\n";
  }

  rows << "*Links\n";
  forEachLink([&](unsigned int s, unsigned int t, double weight, double&) {
    rows << nodeId(s) << " " << nodeId(t) << " " << weight << "\n";
  });
  rows.flush();
  outFile.commit();
}

void StateNetwork::writePajekNetwork(const std::string& filename, bool printFlow) const
{
  if (filename.empty())
    throw std::runtime_error("writePajekNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, m_config.overwriteOutput());

  outFile << "# v" << INFOMAP_VERSION << "\n"
          << "# ./Infomap " << m_config.parsedString << "\n";
  if (haveMemoryInput())
    outFile << "# State network as physical network\n";

  outFile << "*Vertices\n";
  outFile << "#id name " << (printFlow ? "flow" : "weight") << "\n";
  RowBuffer rows(outFile);
  for (const auto& nodeIt : nodes()) {
    const auto& node = nodeIt.second;
    rows << node.id << " \"";
    // Name, default to id
    const auto& nameIt = haveMemoryInput() ? m_names.end() : m_names.find(node.id);
    if (nameIt != m_names.end())
      rows << nameIt->second;
    else
      rows << node.id;
    rows << "\" " << (printFlow ? node.flow : node.weight) << "\n";
  }

  rows << (m_config.printAsUndirected() ? "*Edges" : "*Arcs") << "\n";
  rows << "#source target " << (printFlow ? "flow" : "weight") << "\n";
  forEachLink([&](unsigned int s, unsigned int t, double weight, double& flow) {
    rows << nodeId(s) << " " << nodeId(t) << " " << (printFlow ? flow : weight) << "\n";
  });
  rows.flush();
  outFile.commit();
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
  // Precondition: `id` must exist in m_nodeIds (i.e. be one of nodes()). Every
  // link endpoint is addNode'd before finalize and all callers query ids drawn
  // from nodes(), so this holds; the result is then a valid index in [0,numNodes).
  // For an absent id this returns the lower_bound insertion point (possibly
  // numNodes), which the CSR accessors would read out of bounds -- don't call it
  // with an unknown id.
  return static_cast<unsigned int>(
      std::lower_bound(m_nodeIds.begin(), m_nodeIds.end(), id) - m_nodeIds.begin());
}

void StateNetwork::finalizeLinks()
{
  // Idempotent: build the consumed CSR exactly once. A second call would rebuild
  // from a freed buffer (mode A -> empty CSR) or re-read flow-less map entries
  // (mode B -> wiped flows), so mutations after finalize go through reopenLinks(),
  // which resets m_linksFinalized instead of rebuilding here.
  if (m_linksFinalized) {
    return;
  }
  m_nodeIds = sortedNodeIds();
  if (m_implicitLinks) {
    buildImplicitLinks(); // the links stay in factored form
  } else if (m_useMapBuild) {
    buildLinksFromMap(); // mode B (multilayer): sorted and aggregated already
  } else {
    buildLinksFromBuffer(); // mode A (first-order): sort and merge the flat buffer
  }
  m_linksFinalized = true;
  m_nodes.compact();
  m_physNodes.compact();
  m_names.compact();
}

std::vector<unsigned int> StateNetwork::sortedNodeIds() const
{
  std::vector<unsigned int> ids;
  ids.reserve(m_nodes.size());
  for (const auto& node : m_nodes) {
    ids.push_back(node.first);
  }
  return ids;
}

void StateNetwork::buildLinksFromBuffer()
{
  // The endpoints are first replaced by their node indices in place, as the buffer is
  // consumed here. Every link endpoint was added as a node with the link.
  auto& buf = m_linkBuffer;
  const auto numNodes = static_cast<unsigned int>(m_nodeIds.size());
  {
    const NodeIndexer indexOf(m_nodeIds);
    for (auto& link : buf) {
      link.source = indexOf(link.source);
      link.target = indexOf(link.target);
    }
  }

  if (m_keepArrivalOutWeights) {
    m_arrivalOutWeights.assign(numNodes, 0.0);
    for (const auto& link : buf) {
      m_arrivalOutWeights[link.source] += link.weight;
    }
  }

  // Order the links by (source, target, arrival) through an index permutation, 4 B/link
  // instead of sorting the 16-byte triples. A counting sort by source, which keeps arrival
  // order, leaves only each node's own links to sort by target. A global comparison sort
  // jumps around the whole buffer on every comparison, and was most of this function's time
  // on large networks.
  const std::size_t numTriples = buf.size();
  std::vector<unsigned int> rowStart(static_cast<std::size_t>(numNodes) + 1, 0);
  for (const auto& link : buf) {
    ++rowStart[link.source + 1];
  }
  for (unsigned int i = 0; i < numNodes; ++i) {
    rowStart[i + 1] += rowStart[i];
  }
  std::vector<unsigned int> order(numTriples);
  {
    std::vector<unsigned int> next(rowStart.begin(), rowStart.end() - 1);
    for (std::size_t i = 0; i < numTriples; ++i) {
      order[next[buf[i].source]++] = static_cast<unsigned int>(i);
    }
  }
  for (unsigned int s = 0; s < numNodes; ++s) {
    std::sort(order.begin() + rowStart[s], order.begin() + rowStart[s + 1], [&buf](unsigned int a, unsigned int b) {
      if (buf[a].target != buf[b].target) return buf[a].target < buf[b].target;
      return a < b; // the weights of parallel links are summed in arrival order
    });
  }

  m_links.start(numNodes, numTriples);
  unsigned int numSelfLinks = 0;
  for (std::size_t k = 0; k < numTriples;) {
    const auto& link = buf[order[k]];
    double weight = link.weight;
    for (++k; k < numTriples && buf[order[k]].source == link.source && buf[order[k]].target == link.target; ++k) {
      weight += buf[order[k]].weight;
    }
    if (link.source == link.target) {
      ++numSelfLinks;
    }
    m_links.add(link.source, link.target, weight);
  }

  // Free what the links are built from before finish() sizes the flow array, to keep the
  // transient peak down.
  std::vector<LinkTriple>().swap(m_linkBuffer);
  std::vector<unsigned int>().swap(order);
  std::vector<unsigned int>().swap(rowStart);
  m_links.finish();

  m_totals.numLinks = m_links.numLinks();
  m_totals.numAggregatedLinks = static_cast<unsigned int>(numTriples) - m_totals.numLinks;
  // addLink counted every self-link occurrence. Parallel self-links have just been
  // merged, so count them the way numLinks counts links: two parallel self-loops
  // on a node with no other links made sumDegree() 0, and three made it wrap around.
  m_totals.numSelfLinks = numSelfLinks;

  // The out-weights are deliberately not derived here: first-order consumers don't read
  // them. Leaving them empty avoids a ~per-source std::map.
  m_outWeights.clear();
}

void StateNetwork::buildLinksFromMap()
{
  const NodeIndexer indexOf(m_nodeIds);
  m_links.start(static_cast<unsigned int>(m_nodeIds.size()), m_totals.numLinks);
  for (const auto& node : m_nodeLinkMap) {
    const unsigned int source = indexOf(node.first);
    for (const auto& link : node.second) {
      m_links.add(source, indexOf(link.first), link.second.weight);
    }
  }
  m_links.finish();
  std::size_t e = 0;
  for (const auto& node : m_nodeLinkMap) {
    for (const auto& link : node.second) {
      m_links.flow(e++) = link.second.flow;
    }
  }
}

void StateNetwork::buildImplicitLinks()
{
  if (!m_implicitLinks->finalize(m_nodeIds)) {
    return;
  }

  // The network's totals for the links the factored form stands for, per source node first
  const ImplicitLinks& links = *m_implicitLinks;
  double sumLinkWeight = 0.0;
  double sumSelfLinkWeight = 0.0;
  for (unsigned int s = 0; s < links.numNodes(); ++s) {
    sumLinkWeight += links.outWeight(s);
    sumSelfLinkWeight += links.selfLinkWeight(s);
  }
  m_totals.sumLinkWeight += sumLinkWeight;
  m_totals.linkWeightAdded += sumLinkWeight;
  m_totals.sumSelfLinkWeight += sumSelfLinkWeight;

  // No link is stored as a link of its own
  m_links.release();
  m_links.start(links.numNodes(), 0);
  m_links.finish();
  m_outWeights.clear();
}

void StateNetwork::reopenLinks()
{
  if (m_implicitLinks) {
    materializeImplicitLinks();
  } else if (m_linksFinalized && m_useMapBuild) {
    // The map still holds the links as entered
    useUndirectedLinkView(false);
    m_linksFinalized = false;
  } else if (m_linksFinalized) {
    moveLinksToBuffer();
  }
}

void StateNetwork::moveLinksToBuffer()
{
  // Merged weights become single occurrences; a later finalizeLinks() re-sorts and
  // re-merges them (and any newly appended links).
  // NOTE: interleaving addLink with finalizing reads (numLinks()/outWeights()/
  // forEachLink()) re-runs the full sort+merge on every addLink-after-finalize.
  // The parse path appends all links first and finalizes once, so this is cheap
  // there; callers doing repeated query/append cycles pay O(L log L) per append.
  useUndirectedLinkView(false); // the buffer holds the links as entered
  m_linkBuffer.clear();
  m_linkBuffer.reserve(m_links.numLinks()); // final size is known -> single allocation
  for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
    for (unsigned int e = m_links.rowBegin(s); e < m_links.rowEnd(s); ++e) {
      m_linkBuffer.push_back({ m_nodeIds[s], m_nodeIds[m_links.target(e)], m_links.weight(e) });
    }
  }
  m_links.clear();
  m_linksFinalized = false;
}

void StateNetwork::materializeImplicitLinks()
{
  if (!m_implicitLinks) {
    return;
  }
  if (m_implicitLinks->numLinks > std::numeric_limits<unsigned int>::max()) {
    throw std::runtime_error(fmt::format(FMT_STRING("The multilayer network stands for {} links between state nodes, more than can be stored as links of their own."), m_implicitLinks->numLinks));
  }
  // The links go to the build buffer, as if added one by one, and the next finalize
  // builds the CSR from it. The link counts and weight sums already describe them.
  ensureFinalized();
  std::vector<LinkTriple> buffer;
  buffer.reserve(m_totals.numLinks);
  forEachLink([&](unsigned int s, unsigned int t, double weight, double) {
    buffer.push_back({ m_nodeIds[s], m_nodeIds[t], weight });
  });
  m_implicitLinks.reset();
  m_linkBuffer.swap(buffer);
  m_links.clear();
  m_outWeights.clear();
  m_linksFinalized = false;
}

void StateNetwork::useUndirectedLinkView(bool undirected)
{
  // The undirected coding steps along a link in either direction, so a link a b and its
  // opposite link b a are one link there. The flow model is chosen per run, after the links
  // are added, so the opposite links are summed in a view of the links rather than on input.
  // A later run of the same network with a directed coding brings the links back as entered.
  if (undirected) {
    materializeImplicitLinks();
    ensureFinalized();
  }
  const unsigned int numSummedBefore = m_links.numSummedLinks();
  if (undirected) {
    m_links.sumOppositeLinks();
  } else {
    m_links.restoreOppositeLinks();
  }
  const unsigned int numSummed = m_links.numSummedLinks();
  if (numSummed == numSummedBefore) {
    return;
  }
  m_totals.numLinks = m_links.numLinks();
  m_totals.numAggregatedLinks = m_totals.numAggregatedLinks + numSummed - numSummedBefore;
  if (!m_useMapBuild) {
    m_outWeights.clear(); // derived from the links on demand; a map build keeps the map's
  }
}

void StateNetwork::ensureMapBuild()
{
  // Materialize the nested map (mode B) from the consumed CSR so the map-based
  // mutation APIs (removeLink, undirectedToDirected) work on a mode-A network.
  // No-op when already building the map (e.g. multilayer sub-networks), so those
  // paths are unchanged. The network then stays in map-build mode; a later
  // finalizeLinks() rebuilds the CSR via buildLinksFromMap().
  if (m_useMapBuild) {
    return;
  }
  materializeImplicitLinks();
  ensureFinalized();
  useUndirectedLinkView(false); // the map holds the links as entered
  NodeLinkMap().swap(m_nodeLinkMap);
  m_outWeights.clear();
  const bool haveArrivalOutWeights = m_arrivalOutWeights.size() == m_nodeIds.size();
  // Ids come in ascending order, so each insertion goes at the end: hinted, it
  // takes constant time instead of a walk down the tree.
  for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
    if (m_links.outDegree(s) == 0) {
      continue; // dangling: the historic nested map only held sources with out-links
    }
    const unsigned int srcId = m_nodeIds[s];
    auto& outLinks = m_nodeLinkMap.emplace_hint(m_nodeLinkMap.end(), srcId, OutLinkMap())->second;
    double outWeight = 0.0;
    for (unsigned int e = m_links.rowBegin(s); e < m_links.rowEnd(s); ++e) {
      LinkData linkData(m_links.weight(e));
      linkData.flow = m_links.flow(e);
      outLinks.emplace_hint(outLinks.end(), m_nodeIds[m_links.target(e)], linkData);
      outWeight += m_links.weight(e);
    }
    m_outWeights.emplace_hint(m_outWeights.end(), srcId, haveArrivalOutWeights ? m_arrivalOutWeights[s] : outWeight);
  }
  std::vector<double>().swap(m_arrivalOutWeights);
  m_keepArrivalOutWeights = false;
  m_useMapBuild = true;
  m_linksFinalized = false; // map is now the build rep; CSR will be rebuilt on finalize
}

double StateNetwork::sumLinkFlow() const
{
  ensureFinalized();
  double sum = 0.0;
  if (!m_implicitLinks) {
    for (const double flow : m_links.flows())
      sum += flow;
    return sum;
  }
  const ImplicitLinks& links = *m_implicitLinks;
  for (unsigned int s = 0; s < links.numNodes(); ++s)
    sum += links.outFlow(s);
  return sum;
}

void StateNetwork::deriveOutWeightsIfNeeded()
{
  // Mode A doesn't keep m_outWeights during build (first-order consumers don't
  // read it). Derive it on demand from CSR when the public outWeights() getter is
  // called, so the bound API still returns per-source out-weights. Cleared on
  // every (re)finalize, so it stays consistent.
  if (m_useMapBuild || !m_outWeights.empty()) {
    return;
  }
  ensureFinalized(); // mode A: m_totals.numLinks/CSR are only valid after finalize
  if (m_implicitLinks) {
    std::vector<double> outWeights(m_nodeIds.size(), 0.0);
    forEachLink([&](unsigned int s, unsigned int, double weight, double&) { outWeights[s] += weight; });
    for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
      if (outWeights[s] != 0.0) {
        m_outWeights[m_nodeIds[s]] = outWeights[s];
      }
    }
    return;
  }
  for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
    double w = 0.0;
    for (unsigned int e = m_links.rowBegin(s); e < m_links.rowEnd(s); ++e) {
      w += m_links.weight(e);
    }
    if (w != 0.0) {
      m_outWeights[m_nodeIds[s]] = w;
    }
  }
}

} // namespace infomap
