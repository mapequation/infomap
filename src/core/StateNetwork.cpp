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
#include <stdexcept>
#include <utility>

namespace infomap {

std::pair<StateNetwork::NodeMap::iterator, bool> StateNetwork::addStateNode(const StateNode& node)
{
  auto ret = m_nodes.emplace(node.id, node);
  if (ret.second) {
    // Built links hold each node by its index among the nodes they are built for, and
    // a new node moves those indexes. So the links go back to what they are built from,
    // and the factored form to links of its own, for the next finalize to build them
    // for the nodes there are then.
    if (m_implicitLinks) {
      materializeImplicitLinks();
    } else if (m_linksFinalized && m_useMapBuild) {
      restoreEnteredLinks();
      m_linksFinalized = false;
    } else if (m_linksFinalized) {
      definalize();
    }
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
    ++m_numLinksIgnoredByWeightThreshold;
    m_totalLinkWeightIgnored += weight;
    return false;
  }
  m_totalLinkWeightAdded += weight;

  if (sourceId == targetId) {
    ++m_numSelfLinksFound;
    if (m_config.noSelfLinks) {
      return false;
    }
    ++m_numSelfLinks;
    m_sumSelfLinkWeight += weight;
  }

  addNodeIfNew(sourceId);
  addNodeIfNew(targetId);

  m_sumLinkWeight += weight;

  if (m_useMapBuild) {
    return addLinkToMap(sourceId, targetId, weight); // mode B (multilayer)
  }

  // mode A (first-order): deferred storage -- append now, aggregate in
  // finalizeLinks(). New-vs-aggregated isn't known until then, so the return
  // value becomes "accepted" (passed the filters above) rather than "new unique".
  materializeImplicitLinks(); // a link of its own joins the ones the factored form stands for
  if (m_linksFinalized) {
    definalize(); // re-entered build (e.g. accumulate=true read, addLink after run)
  }
  ++m_rawLinkCount;
  m_linkBuffer.push_back({ sourceId, targetId, weight });
  return true;
}

bool StateNetwork::addLinkToMap(unsigned int sourceId, unsigned int targetId, double weight)
{
  // Mode B (multilayer): eager aggregation into the nested map, exactly as the
  // pre-CSR build did. Multilayer expansion reads this map and outWeights()
  // mid-build, so both must stay populated with the original arrival-order sums.
  if (m_linksFinalized) {
    // A link added after a CSR build: the map is still the source of truth in
    // mode B, so just invalidate the cached CSR for the next finalize.
    restoreEnteredLinks();
    m_linksFinalized = false;
  }

  ++m_numLinks;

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
      ++m_numAggregatedLinks;
      --m_numLinks;
      if (sourceId == targetId) {
        --m_numSelfLinks; // merged into an existing self-link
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

  if (m_linksFinalized) {
    // The links were built from the map before this removal, with the link counted.
    // Take them back to the links as entered, and let the next finalize build them
    // from the map again.
    restoreEnteredLinks();
    m_linksFinalized = false;
  }

  targetMap.erase(itTarget);
  if (targetMap.empty()) {
    m_nodeLinkMap.erase(itSource);
  } else if (m_numAggregatedLinks > 0) {
    // Guard the unsigned counter: it's 0 for networks with no aggregated
    // duplicates (per-edge occurrence counts aren't tracked, so this can't be
    // exact, but must not underflow now that numAggregatedLinks() is exposed).
    --m_numAggregatedLinks;
  }

  --m_numLinks;
  m_sumLinkWeight -= weight;
  m_totalLinkWeightAdded -= weight;

  if (sourceId == targetId) {
    --m_numSelfLinksFound;
    --m_numSelfLinks;
    m_sumSelfLinkWeight -= weight;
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
  // releaseInputNetworkIfCli() calls this before runTrials(); the pre-CSR build
  // freed its nested map here, so the CSR (and outWeights) must be freed too
  // (vector::clear keeps capacity, so swap with empty).
  NodeLinkMap().swap(m_nodeLinkMap);
  std::vector<LinkTriple>().swap(m_linkBuffer);
  std::vector<unsigned int>().swap(m_nodeIds);
  std::vector<unsigned int>().swap(m_linkOffsets);
  std::vector<unsigned int>().swap(m_linkTargets);
  std::vector<double>().swap(m_linkWeights);
  std::vector<double>().swap(m_linkFlows);
  std::map<unsigned int, double>().swap(m_outWeights);
  std::deque<DroppedOppositeLink>().swap(m_droppedOppositeLinks);
  m_haveUndirectedLinkView = false;
  m_implicitLinks.reset();
  // Mark finalized (CSR is "built" -- it's just empty) and zero the raw count so a
  // lazy finalize triggered after clearLinks() can't rebuild a bogus CSR or compute
  // m_numAggregatedLinks = m_rawLinkCount - 0. m_numLinks/m_numAggregatedLinks keep
  // their pre-clear values so a post-clear numLinks() still reports the count (as
  // before); forEachLink() yields nothing by design (empty node list).
  // An unbuilt buffer was never merged, so m_numLinks never counted its links and its
  // self-link occurrences are not distinct self-links either. Keeping them would make
  // sumDegree() = 2 * numLinks() - numSelfLinks() wrap around.
  if (!m_useMapBuild && !m_linksFinalized) {
    m_numSelfLinks = 0;
  }
  m_rawLinkCount = 0;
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
  std::vector<unsigned int>().swap(m_linkOffsets);
  std::vector<unsigned int>().swap(m_linkTargets);
  std::vector<double>().swap(m_linkWeights);
  std::vector<double>().swap(m_linkFlows);
  std::deque<DroppedOppositeLink>().swap(m_droppedOppositeLinks);
  m_haveUndirectedLinkView = false;
  m_implicitLinks.reset();
  m_physNodes.clear();
  m_knownPhysIds.clear();
  m_outWeights.clear();
  m_names.clear();

  m_linksFinalized = false;
  m_rawLinkCount = 0;
  m_useMapBuild = false; // reset build mode so a reused instance defaults to mode A
  m_haveDirectedInput = false;
  m_haveMemoryInput = false;
  m_numStateNodesFound = 0;
  m_numPhysicalNodesFound = 0;
  m_numLinks = 0;
  m_numSelfLinksFound = 0;
  m_sumLinkWeight = 0.0;
  m_numSelfLinks = 0;
  m_sumSelfLinkWeight = 0.0;
  m_numAggregatedLinks = 0;
  m_totalLinkWeightAdded = 0.0;
  m_numLinksIgnoredByWeightThreshold = 0;
  m_totalLinkWeightIgnored = 0.0;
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

void StateNetwork::useUndirectedLinkView(bool undirected)
{
  // The undirected coding steps along a link in either direction, so a link a b and its
  // opposite link b a are one link there, summed at the lower source index. The flow model is
  // chosen per run, after the links are added, so the opposite links are summed in this view
  // of the CSR rather than on input. Only the dropped half of each pair is set aside: a later
  // run of the same network with a directed coding rebuilds the links as entered from it.
  if (!undirected) {
    restoreEnteredLinks();
    return;
  }
  materializeImplicitLinks();
  ensureFinalized();
  if (m_haveUndirectedLinkView) {
    return;
  }

  // In place, in one pass over the rows in order. A link s t with t < s is dropped when its
  // opposite link t s exists, and its weight is added to t s. Row t is compacted already, as
  // t < s, and still holds t s, which is not dropped since s > t. Both CSR builds keep each
  // row sorted on target index, and compacting keeps that order.
  const unsigned int numNodes = static_cast<unsigned int>(m_nodeIds.size());
  unsigned int numKept = 0;
  unsigned int rowBegin = 0;
  for (unsigned int s = 0; s < numNodes; ++s) {
    const unsigned int rowEnd = m_linkOffsets[s + 1];
    m_linkOffsets[s] = numKept;
    for (unsigned int e = rowBegin; e < rowEnd; ++e) {
      const auto t = m_linkTargets[e];
      const auto weight = m_linkWeights[e];
      if (t < s) {
        const auto first = m_linkTargets.begin() + m_linkOffsets[t];
        const auto last = m_linkTargets.begin() + m_linkOffsets[t + 1];
        const auto opposite = std::lower_bound(first, last, s);
        if (opposite != last && *opposite == s) {
          auto& oppositeWeight = m_linkWeights[opposite - m_linkTargets.begin()];
          m_droppedOppositeLinks.push_back({ s, t, weight, oppositeWeight });
          oppositeWeight += weight;
          continue;
        }
      }
      m_linkTargets[numKept] = t;
      m_linkWeights[numKept] = weight;
      ++numKept;
    }
    rowBegin = rowEnd;
  }
  m_linkOffsets[numNodes] = numKept;
  if (m_droppedOppositeLinks.empty()) {
    return; // every link stayed in place: the view is the links as entered
  }

  // Shrinking keeps the allocation, so the view needs no memory of its own
  m_linkTargets.resize(numKept);
  m_linkWeights.resize(numKept);
  std::vector<double>().swap(m_linkFlows); // flow is per run; free it before sizing it for the view
  m_linkFlows.assign(numKept, 0.0);
  m_enteredNumLinks = m_numLinks;
  m_enteredNumAggregatedLinks = m_numAggregatedLinks;
  m_numLinks = numKept;
  m_numAggregatedLinks += static_cast<unsigned int>(m_droppedOppositeLinks.size());
  if (!m_useMapBuild) {
    m_outWeights.clear(); // mode A derives it from the CSR on demand; mode B keeps the map's
  }
  m_haveUndirectedLinkView = true;
}

void StateNetwork::restoreEnteredLinks()
{
  if (!m_haveUndirectedLinkView) {
    return;
  }
  // Give each summed link its weight as entered back. Subtracting the dropped weight would
  // not, as floating-point addition rounds.
  for (const auto& dropped : m_droppedOppositeLinks) {
    const auto first = m_linkTargets.begin() + m_linkOffsets[dropped.target];
    const auto last = m_linkTargets.begin() + m_linkOffsets[dropped.target + 1];
    m_linkWeights[std::lower_bound(first, last, dropped.source) - m_linkTargets.begin()] = dropped.oppositeWeight;
  }
  std::vector<double>().swap(m_linkFlows); // the view's flows belong to its links

  // Rebuild the rows with the dropped links merged back in target order. They were set aside
  // in row order, and in target order within a row.
  const unsigned int numNodes = static_cast<unsigned int>(m_nodeIds.size());
  std::vector<unsigned int> offsets(numNodes + 1, 0);
  std::vector<unsigned int> targets;
  std::vector<double> weights;
  targets.reserve(m_enteredNumLinks);
  weights.reserve(m_enteredNumLinks);
  auto dropped = m_droppedOppositeLinks.cbegin();
  const auto droppedEnd = m_droppedOppositeLinks.cend();
  for (unsigned int s = 0; s < numNodes; ++s) {
    for (unsigned int e = m_linkOffsets[s]; e < m_linkOffsets[s + 1]; ++e) {
      for (; dropped != droppedEnd && dropped->source == s && dropped->target < m_linkTargets[e]; ++dropped) {
        targets.push_back(dropped->target);
        weights.push_back(dropped->weight);
      }
      targets.push_back(m_linkTargets[e]);
      weights.push_back(m_linkWeights[e]);
    }
    for (; dropped != droppedEnd && dropped->source == s; ++dropped) {
      targets.push_back(dropped->target);
      weights.push_back(dropped->weight);
    }
    offsets[s + 1] = static_cast<unsigned int>(targets.size());
  }
  m_linkOffsets.swap(offsets);
  m_linkTargets.swap(targets);
  m_linkWeights.swap(weights);
  // Free the view before sizing the flow array
  std::vector<unsigned int>().swap(offsets);
  std::vector<unsigned int>().swap(targets);
  std::vector<double>().swap(weights);
  std::deque<DroppedOppositeLink>().swap(m_droppedOppositeLinks);

  m_linkFlows.assign(m_linkTargets.size(), 0.0); // the next run computes the flow anew
  m_numLinks = m_enteredNumLinks;
  m_numAggregatedLinks = m_enteredNumAggregatedLinks;
  if (!m_useMapBuild) {
    m_outWeights.clear();
  }
  m_haveUndirectedLinkView = false;
}

void StateNetwork::finalizeLinks()
{
  // Idempotent: build the consumed CSR exactly once. A second call would rebuild
  // from a freed buffer (mode A -> empty CSR) or re-read flow-less map entries
  // (mode B -> wiped flows), so mutations after finalize go through definalize()
  // / addLinkToMap() which reset m_linksFinalized instead of rebuilding here.
  if (m_linksFinalized) {
    return;
  }
  if (m_implicitLinks) {
    buildImplicitLinks(); // the links stay in factored form: no CSR to build
  } else if (m_useMapBuild) {
    buildCsrFromMap(); // mode B (multilayer): sorted+aggregated map -> CSR
  } else {
    buildCsrFromBuffer(); // mode A (first-order): sort + merge the flat buffer -> CSR
  }
  m_linksFinalized = true;
  m_nodes.compact();
  m_physNodes.compact();
  m_names.compact();
}

void StateNetwork::buildCsrFromBuffer()
{
  // Node index = sorted position in m_nodes (every link endpoint was addNode'd
  // during addLink), so index->id is direct and id->index is a binary search.
  m_nodeIds.clear();
  m_nodeIds.reserve(m_nodes.size());
  for (const auto& n : m_nodes) {
    m_nodeIds.push_back(n.first);
  }

  // Order the links by (source, target, arrival) through an index permutation,
  // 4 B/link instead of sorting the 16-byte triples. Arrival order within each
  // (source, target) pair makes the left-to-right weight merge below sum
  // duplicates exactly as the old map's '+=' did, bit-for-bit identical.
  //
  // The endpoints are first replaced by their node indices in place (the buffer
  // is consumed here). A counting sort by source index, which keeps arrival order,
  // then leaves only each node's own links to sort by target. A global comparison sort of the permutation instead jumps
  // around the whole buffer on every comparison, and was most of this function's
  // time on large networks.
  const std::size_t numTriples = m_linkBuffer.size();
  auto& buf = m_linkBuffer;
  const unsigned int numNodes = static_cast<unsigned int>(m_nodeIds.size());
  // A binary search per endpoint mispredicts its way through m_nodeIds, so when the
  // ids are dense enough, look them up in a table indexed by id instead.
  const unsigned int maxId = numNodes == 0 ? 0 : m_nodeIds.back();
  if (numNodes > 0 && maxId / 4 < numNodes) {
    std::vector<unsigned int> indexById(static_cast<std::size_t>(maxId) + 1);
    for (unsigned int i = 0; i < numNodes; ++i) {
      indexById[m_nodeIds[i]] = i;
    }
    for (auto& link : buf) {
      link.source = indexById[link.source];
      link.target = indexById[link.target];
    }
  } else {
    for (auto& link : buf) {
      link.source = indexOfId(link.source);
      link.target = indexOfId(link.target);
    }
  }

  if (m_keepArrivalOutWeights) {
    m_arrivalOutWeights.assign(numNodes, 0.0);
    for (const auto& link : buf) {
      m_arrivalOutWeights[link.source] += link.weight;
    }
  }

  std::vector<unsigned int> rowStart(numNodes + 1, 0);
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
      return a < b; // arrival-order tiebreak keeps the weight sum bit-exact
    });
  }

  m_linkOffsets.assign(numNodes + 1, 0);
  m_linkTargets.clear();
  m_linkWeights.clear();
  m_linkTargets.reserve(numTriples);
  m_linkWeights.reserve(numTriples);

  std::size_t k = 0;
  unsigned int curSourceIndex = 0;
  unsigned int numSelfLinks = 0;
  while (k < numTriples) {
    const unsigned int srcIdx = buf[order[k]].source;
    const unsigned int tgtIdx = buf[order[k]].target;
    double w = buf[order[k]].weight;
    std::size_t m = k + 1;
    while (m < numTriples && buf[order[m]].source == srcIdx && buf[order[m]].target == tgtIdx) {
      w += buf[order[m]].weight; // arrival order via the index tiebreak
      ++m;
    }
    if (srcIdx == tgtIdx) {
      ++numSelfLinks;
    }
    while (curSourceIndex < srcIdx) {
      m_linkOffsets[++curSourceIndex] = static_cast<unsigned int>(m_linkTargets.size());
    }
    m_linkTargets.push_back(tgtIdx);
    m_linkWeights.push_back(w);
    k = m;
  }
  while (curSourceIndex < numNodes) {
    m_linkOffsets[++curSourceIndex] = static_cast<unsigned int>(m_linkTargets.size());
  }

  // Free the build buffer + permutation before sizing the flow array, to keep
  // the transient peak down.
  std::vector<LinkTriple>().swap(m_linkBuffer);
  std::vector<unsigned int>().swap(order);
  std::vector<unsigned int>().swap(rowStart);

  m_numLinks = static_cast<unsigned int>(m_linkTargets.size());
  m_numAggregatedLinks = m_rawLinkCount - m_numLinks;
  // addLink counted every self-link occurrence. Parallel self-links have just been
  // merged, so count them the way m_numLinks counts links: two parallel self-loops
  // on a node with no other links made sumDegree() 0, and three made it wrap around.
  m_numSelfLinks = numSelfLinks;
  m_linkFlows.assign(m_linkTargets.size(), 0.0);

  // m_outWeights is deliberately NOT derived in mode A: first-order consumers
  // don't read it (only the multilayer mode-B expansion does, where it's kept
  // eager in addLinkToMap). Leaving it empty avoids a ~per-source std::map.
  m_outWeights.clear();
}

void StateNetwork::definalize()
{
  // Move CSR rows back into the flat buffer so building can continue. Merged
  // weights become single occurrences; a later finalizeLinks() re-sorts and
  // re-merges them (and any newly appended links).
  // NOTE: interleaving addLink with finalizing reads (numLinks()/outWeights()/
  // forEachLink()) re-runs the full sort+merge on every addLink-after-finalize.
  // The parse path appends all links first and finalizes once, so this is cheap
  // there; callers doing repeated query/append cycles pay O(L log L) per append.
  restoreEnteredLinks(); // the buffer holds the links as entered
  m_linkBuffer.clear();
  m_linkBuffer.reserve(m_linkTargets.size()); // final size is known -> single allocation
  m_rawLinkCount = 0;
  for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
    for (unsigned int e = m_linkOffsets[s]; e < m_linkOffsets[s + 1]; ++e) {
      m_linkBuffer.push_back({ m_nodeIds[s], m_nodeIds[m_linkTargets[e]], m_linkWeights[e] });
      ++m_rawLinkCount;
    }
  }
  m_linkOffsets.clear();
  m_linkTargets.clear();
  m_linkWeights.clear();
  m_linkFlows.clear();
  m_linksFinalized = false;
}

void StateNetwork::buildCsrFromMap()
{
  m_nodeIds.clear();
  m_nodeIds.reserve(m_nodes.size());
  for (const auto& n : m_nodes) {
    m_nodeIds.push_back(n.first);
  }

  const unsigned int numNodes = static_cast<unsigned int>(m_nodeIds.size());
  m_linkOffsets.assign(numNodes + 1, 0);
  m_linkTargets.clear();
  m_linkWeights.clear();
  m_linkFlows.clear();
  m_linkTargets.reserve(m_numLinks);
  m_linkWeights.reserve(m_numLinks);
  m_linkFlows.reserve(m_numLinks);

  unsigned int curSourceIndex = 0;
  unsigned int linkCount = 0;
  for (const auto& node : m_nodeLinkMap) {
    const unsigned int srcIdx = indexOfId(node.first);
    while (curSourceIndex < srcIdx) {
      m_linkOffsets[++curSourceIndex] = linkCount;
    }
    for (const auto& link : node.second) {
      m_linkTargets.push_back(indexOfId(link.first));
      m_linkWeights.push_back(link.second.weight);
      m_linkFlows.push_back(link.second.flow);
      ++linkCount;
    }
  }
  while (curSourceIndex < numNodes) {
    m_linkOffsets[++curSourceIndex] = linkCount;
  }
}

void StateNetwork::ensureMapBuild()
{
  // Materialize the nested map (mode B) from the consumed CSR so the map-based
  // mutation APIs (removeLink, undirectedToDirected) work on a mode-A network.
  // No-op when already building the map (e.g. multilayer sub-networks), so those
  // paths are unchanged. The network then stays in map-build mode; a later
  // finalizeLinks() rebuilds the CSR via buildCsrFromMap().
  if (m_useMapBuild) {
    return;
  }
  materializeImplicitLinks();
  ensureFinalized();
  restoreEnteredLinks(); // the map holds the links as entered
  NodeLinkMap().swap(m_nodeLinkMap);
  m_outWeights.clear();
  const bool haveArrivalOutWeights = m_arrivalOutWeights.size() == m_nodeIds.size();
  // Ids come in ascending order, so each insertion goes at the end: hinted, it
  // takes constant time instead of a walk down the tree.
  for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
    if (m_linkOffsets[s] == m_linkOffsets[s + 1]) {
      continue; // dangling: the historic nested map only held sources with out-links
    }
    const unsigned int srcId = m_nodeIds[s];
    auto& outLinks = m_nodeLinkMap.emplace_hint(m_nodeLinkMap.end(), srcId, OutLinkMap())->second;
    double outWeight = 0.0;
    for (unsigned int e = m_linkOffsets[s]; e < m_linkOffsets[s + 1]; ++e) {
      LinkData linkData(m_linkWeights[e]);
      linkData.flow = m_linkFlows[e];
      outLinks.emplace_hint(outLinks.end(), m_nodeIds[m_linkTargets[e]], linkData);
      outWeight += m_linkWeights[e];
    }
    m_outWeights.emplace_hint(m_outWeights.end(), srcId, haveArrivalOutWeights ? m_arrivalOutWeights[s] : outWeight);
  }
  std::vector<double>().swap(m_arrivalOutWeights);
  m_keepArrivalOutWeights = false;
  m_useMapBuild = true;
  m_linksFinalized = false; // map is now the build rep; CSR will be rebuilt on finalize
}

void StateNetwork::buildImplicitLinks()
{
  ImplicitLinks& links = *m_implicitLinks;
  if (!links.build) {
    return;
  }
  const ImplicitLinks::Build& build = *links.build;

  m_nodeIds.clear();
  m_nodeIds.reserve(m_nodes.size());
  for (const auto& n : m_nodes) {
    m_nodeIds.push_back(n.first);
  }
  const unsigned int numNodes = static_cast<unsigned int>(m_nodeIds.size());

  // As in buildCsrFromBuffer: a table indexed by id when the ids are dense enough
  std::vector<unsigned int> indexById;
  const unsigned int maxId = numNodes == 0 ? 0 : m_nodeIds.back();
  if (numNodes > 0 && maxId / 4 < numNodes) {
    indexById.resize(static_cast<std::size_t>(maxId) + 1);
    for (unsigned int i = 0; i < numNodes; ++i) {
      indexById[m_nodeIds[i]] = i;
    }
  }
  const auto indexOf = [&](unsigned int id) { return indexById.empty() ? indexOfId(id) : indexById[id]; };

  links.intraScale.assign(numNodes, 0.0);
  links.relaxScale.assign(numNodes, 0.0);
  links.intraFlowScale.assign(numNodes, 0.0);
  links.relaxFlowScale.assign(numNodes, 0.0);
  for (const auto& scale : build.nodeScales) {
    const unsigned int index = indexOf(scale.id);
    links.intraScale[index] = scale.intraScale;
    links.relaxScale[index] = scale.relaxScale;
  }

  // Group the state nodes by physical node, each group by ascending index
  const unsigned int noGroup = std::numeric_limits<unsigned int>::max();
  std::vector<std::pair<unsigned int, unsigned int>> physIdAndIndex;
  physIdAndIndex.reserve(build.nodeGroups.size());
  for (const auto& nodeGroup : build.nodeGroups) {
    physIdAndIndex.emplace_back(nodeGroup.physId, indexOf(nodeGroup.id));
  }
  std::sort(physIdAndIndex.begin(), physIdAndIndex.end());
  links.groupOfNode.assign(numNodes, noGroup);
  links.groupOffsets.clear();
  links.groupNodes.clear();
  links.groupNodes.reserve(numNodes);
  for (std::size_t i = 0; i < physIdAndIndex.size(); ++i) {
    if (i == 0 || physIdAndIndex[i].first != physIdAndIndex[i - 1].first) {
      links.groupOffsets.push_back(static_cast<unsigned int>(links.groupNodes.size()));
    }
    links.groupOfNode[physIdAndIndex[i].second] = static_cast<unsigned int>(links.groupOffsets.size()) - 1;
    links.groupNodes.push_back(physIdAndIndex[i].second);
  }
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (links.groupOfNode[i] == noGroup) {
      links.groupOfNode[i] = static_cast<unsigned int>(links.groupOffsets.size());
      links.groupOffsets.push_back(static_cast<unsigned int>(links.groupNodes.size()));
      links.groupNodes.push_back(i);
    }
  }
  links.groupOffsets.push_back(static_cast<unsigned int>(links.groupNodes.size()));

  // The intra-layer links by source index, each row sorted by target index
  const std::size_t numIntraLinks = build.intraLinks.size();
  links.offsets.assign(numNodes + 1, 0);
  std::vector<unsigned int> sourceIndex(numIntraLinks);
  for (std::size_t i = 0; i < numIntraLinks; ++i) {
    sourceIndex[i] = indexOf(build.intraLinks[i].source);
    ++links.offsets[sourceIndex[i] + 1];
  }
  for (unsigned int i = 0; i < numNodes; ++i) {
    links.offsets[i + 1] += links.offsets[i];
  }
  std::vector<std::pair<unsigned int, double>> rows(numIntraLinks);
  {
    std::vector<unsigned int> next(links.offsets.begin(), links.offsets.end() - 1);
    for (std::size_t i = 0; i < numIntraLinks; ++i) {
      rows[next[sourceIndex[i]]++] = { indexOf(build.intraLinks[i].target), build.intraLinks[i].weight };
    }
  }
  links.targets.resize(numIntraLinks);
  links.weights.resize(numIntraLinks);
  for (unsigned int s = 0; s < numNodes; ++s) {
    std::sort(rows.begin() + links.offsets[s], rows.begin() + links.offsets[s + 1]);
  }
  for (std::size_t i = 0; i < numIntraLinks; ++i) {
    links.targets[i] = rows[i].first;
    links.weights[i] = rows[i].second;
  }
  links.build.reset();

  // The sums the scales apply to, here once for the flow and for every total
  const unsigned int numGroups = links.numGroups();
  links.intraWeight.assign(numNodes, 0.0);
  links.groupWeight.assign(numGroups, 0.0);
  links.groupIntraDegree.assign(numGroups, 0);
  for (unsigned int group = 0; group < numGroups; ++group) {
    for (unsigned int i = links.groupOffsets[group]; i < links.groupOffsets[group + 1]; ++i) {
      const unsigned int u = links.groupNodes[i];
      for (unsigned int e = links.offsets[u]; e < links.offsets[u + 1]; ++e) {
        links.intraWeight[u] += links.weights[e];
      }
      links.groupWeight[group] += links.intraWeight[u];
      links.groupIntraDegree[group] += links.intraDegree(u);
    }
  }

  // The network's totals for the links the factored form stands for, per source node first
  double sumLinkWeight = 0.0;
  double sumSelfLinkWeight = 0.0;
  for (unsigned int s = 0; s < numNodes; ++s) {
    sumLinkWeight += links.outWeight(s);
    sumSelfLinkWeight += links.selfLinkWeight(s);
  }
  m_sumLinkWeight += sumLinkWeight;
  m_totalLinkWeightAdded += sumLinkWeight;
  m_sumSelfLinkWeight += sumSelfLinkWeight;

  // The same links by physical node, sorted by target: every target belongs to one layer
  // and so to one state node of the physical node, which makes the order unique
  links.groupLinkOffsets.assign(numGroups + 1, 0);
  for (unsigned int group = 0; group < numGroups; ++group) {
    links.groupLinkOffsets[group + 1] = links.groupLinkOffsets[group] + links.groupIntraDegree[group];
  }
  links.groupLinkSources.resize(numIntraLinks);
  links.groupLinkTargets.resize(numIntraLinks);
  links.groupLinkWeights.resize(numIntraLinks);
  {
    struct GroupLink {
      unsigned int target;
      unsigned int source;
      double weight;
    };
    std::vector<GroupLink> groupLinks;
    for (unsigned int group = 0; group < numGroups; ++group) {
      groupLinks.clear();
      for (unsigned int i = links.groupOffsets[group]; i < links.groupOffsets[group + 1]; ++i) {
        const unsigned int u = links.groupNodes[i];
        for (unsigned int e = links.offsets[u]; e < links.offsets[u + 1]; ++e) {
          groupLinks.push_back({ links.targets[e], u, links.weights[e] });
        }
      }
      std::sort(groupLinks.begin(), groupLinks.end(), [](const GroupLink& a, const GroupLink& b) { return a.target < b.target; });
      unsigned int next = links.groupLinkOffsets[group];
      for (const auto& link : groupLinks) {
        links.groupLinkSources[next] = link.source;
        links.groupLinkTargets[next] = link.target;
        links.groupLinkWeights[next] = link.weight;
        ++next;
      }
    }
  }

  // The same links by target, sorted by source: the sources are visited in ascending order
  links.inOffsets.assign(numNodes + 1, 0);
  for (std::size_t i = 0; i < numIntraLinks; ++i) {
    ++links.inOffsets[links.targets[i] + 1];
  }
  for (unsigned int i = 0; i < numNodes; ++i) {
    links.inOffsets[i + 1] += links.inOffsets[i];
  }
  links.inSources.resize(numIntraLinks);
  links.inWeights.resize(numIntraLinks);
  {
    std::vector<unsigned int> next(links.inOffsets.begin(), links.inOffsets.end() - 1);
    for (unsigned int u = 0; u < numNodes; ++u) {
      for (unsigned int e = links.offsets[u]; e < links.offsets[u + 1]; ++e) {
        const unsigned int position = next[links.targets[e]]++;
        links.inSources[position] = u;
        links.inWeights[position] = links.weights[e];
      }
    }
  }

  // No link is stored as a link of its own
  m_linkOffsets.assign(numNodes + 1, 0);
  std::vector<unsigned int>().swap(m_linkTargets);
  std::vector<double>().swap(m_linkWeights);
  std::vector<double>().swap(m_linkFlows);
  m_outWeights.clear();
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
  buffer.reserve(m_numLinks);
  forEachLink([&](unsigned int s, unsigned int t, double weight, double&) {
    buffer.push_back({ m_nodeIds[s], m_nodeIds[t], weight });
  });
  m_implicitLinks.reset();
  m_linkBuffer.swap(buffer);
  m_rawLinkCount = static_cast<unsigned int>(m_linkBuffer.size());
  m_linkOffsets.clear();
  m_outWeights.clear();
  m_linksFinalized = false;
}

double StateNetwork::sumLinkFlow() const
{
  ensureFinalized();
  double sum = 0.0;
  if (!m_implicitLinks) {
    for (const double flow : m_linkFlows)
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
  ensureFinalized(); // mode A: m_numLinks/CSR are only valid after finalize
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
    for (unsigned int e = m_linkOffsets[s]; e < m_linkOffsets[s + 1]; ++e) {
      w += m_linkWeights[e];
    }
    if (w != 0.0) {
      m_outWeights[m_nodeIds[s]] = w;
    }
  }
}

} // namespace infomap
