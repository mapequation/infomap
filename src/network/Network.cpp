/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Network.h"
#include "InputFile.h"
#include "JsonNetworkInputParser.h"
#include "NetworkInputParser.h"
#include "NetworkSource.h"
#include "../utils/Console.h"
#include "../utils/FileURI.h"
#include "../utils/InfomapError.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <cmath>
#include <algorithm>
#include <exception>
#include <stdexcept>
#include <utility>

namespace infomap {

namespace {

  // A node weight feeds the flow like a link weight, so it gets the same check as the
  // network file readers give it. The bindings come this way.
  void requireNodeWeight(unsigned int id, double weight)
  {
    if (!std::isfinite(weight) || weight < 0) {
      throw std::invalid_argument(fmt::format(FMT_STRING("Node weight must be finite and non-negative, got {} for node {}"), weight, id));
    }
  }

} // namespace

void Network::setConfig(Config config)
{
  m_config = std::move(config);
  m_multilayerStateIdBitShift = m_config.matchableMultilayerIds == 0
      ? 0
      : static_cast<unsigned int>(std::ceil(std::log2(m_config.matchableMultilayerIds)));
}

bool Network::haveLinksThatAreLeftOutBy(double weightThreshold, bool noSelfLinks) const
{
  if (!m_multilayerInput.layers.empty() || !m_expandedInput.layers.empty())
    return false;
  if (noSelfLinks && numSelfLinks() > 0)
    return true;
  bool haveLighterLink = false;
  if (weightThreshold > 0.0)
    forEachLink([&](unsigned int, unsigned int, double weight) { haveLighterLink = haveLighterLink || weight < weightThreshold; });
  return haveLighterLink;
}

void Network::clear()
{
  m_nodes.clear();
  m_knownNodeIds.clear();
  m_links.clear();
  m_physNodes.clear();
  m_knownPhysIds.clear();
  m_names.clear();
  m_source.clear();

  m_input = InputTraits();
  m_numPhysicalNodesFound = 0;
  m_physNodesAreReleased = false;
  m_bipartiteStartId = 0;
  m_interLayerPriorWeight = 0.0;
  m_layers.clear();

  m_multilayerInput.clear();
  m_expandedInput.clear();
  m_isExpanded = false;
  m_expandedNodes.clear();
  m_nodesToWeigh.clear();
  m_layerNodes.clear();
  m_numInterLayerLinks = 0;
  m_numIntraLayerLinks = 0;
  m_haveSimulatedInterLayerLinks = false;

  // Meta data
  m_metaData.clear();
  m_numMetaDataColumns = 0;

  // Embedded initial partition
  m_initialPartitionPaths.clear();
}

// --- Nodes and links ---

std::pair<Network::NodeMap::iterator, bool> Network::addStateNode(const StateNode& node)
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

void Network::KnownIds::insert(unsigned int id, std::size_t numKnown)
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

void Network::addNodeIfNew(unsigned int id)
{
  if (m_knownNodeIds.contains(id)) {
    return;
  }
  if (!addNode(id).second) {
    m_knownNodeIds.insert(id, m_nodes.size()); // known before, but its id didn't fit the bitmap then
  }
}

void Network::addPhysicalNodeIfNew(unsigned int physId)
{
  if (!m_knownPhysIds.contains(physId)) {
    addPhysicalNode(physId);
  }
}

std::pair<Network::NodeMap::iterator, bool> Network::addStateNode(unsigned int id, unsigned int physId)
{
  m_input.askedForHigherOrder = true;
  return addStateNode(StateNode(id, physId));
}

std::pair<Network::NodeMap::iterator, bool> Network::addStateNode(unsigned int id, unsigned int physId, std::string name)
{
  m_input.askedForHigherOrder = true;
  return addStateNode(StateNode(id, physId, std::move(name)));
}

std::pair<Network::NodeMap::iterator, bool> Network::addStateNode(unsigned int id, unsigned int physId, double weight)
{
  return addStateNode(id, physId, std::string(), weight);
}

std::pair<Network::NodeMap::iterator, bool> Network::addStateNode(unsigned int id, unsigned int physId, std::string name, double weight)
{
  requireNodeWeight(id, weight);
  auto ret = addStateNode(id, physId, std::move(name));
  ret.first->second.weight = weight;
  m_input.haveStateNodeWeights = true;
  return ret;
}

std::pair<Network::NodeMap::iterator, bool> Network::addNode(unsigned int id)
{
  return addStateNode(StateNode(id));
}

std::pair<Network::NodeMap::iterator, bool> Network::addNode(unsigned int id, double weight)
{
  requireNodeWeight(id, weight);
  auto ret = addNode(id);
  auto& node = ret.first->second;
  node.weight = weight;
  return ret;
}

std::pair<Network::NodeMap::iterator, bool> Network::addNode(unsigned int id, std::string name)
{
  m_names.emplace(id).first->second = std::move(name);
  return addNode(id);
}

std::pair<Network::NodeMap::iterator, bool> Network::addNode(unsigned int id, std::string name, double weight)
{
  requireNodeWeight(id, weight); // before the name is kept
  m_names.emplace(id).first->second = std::move(name);
  return addNode(id, weight);
}

PhysNode& Network::addPhysicalNode(unsigned int physId)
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

void Network::releasePhysicalNodes()
{
  m_physNodes.clear();
  m_knownPhysIds.clear();
  m_physNodesAreReleased = true;
}

void Network::restorePhysicalNodes()
{
  for (const auto& it : m_nodes) {
    const auto physId = it.second.physicalId;
    m_physNodes.emplace(physId, PhysNode(physId));
    m_knownPhysIds.insert(physId, m_physNodes.size());
  }
  m_numPhysicalNodesFound = static_cast<unsigned int>(m_physNodes.size());
  m_physNodesAreReleased = false;
}

PhysNode& Network::addPhysicalNode(unsigned int physId, double weight)
{
  auto& physNode = addPhysicalNode(physId);
  physNode.weight = weight;
  physNode.hasWeight = true;
  m_input.haveNodeWeights = true;
  return physNode;
}

PhysNode& Network::addPhysicalNode(unsigned int physId, const std::string& name)
{
  auto& physNode = addPhysicalNode(physId);
  m_names.emplace(physId).first->second = name;
  return physNode;
}

PhysNode& Network::addPhysicalNode(unsigned int physId, double weight, const std::string& name)
{
  auto& physNode = addPhysicalNode(physId, weight);
  m_names.emplace(physId).first->second = name;
  return physNode;
}

std::pair<IdMap<std::string>::iterator, bool> Network::addName(unsigned int id, const std::string& name)
{
  m_source.addOther();
  return m_names.emplace(id, name);
}

bool Network::addLink(unsigned int sourceId, unsigned int targetId, double weight)
{
  m_source.addOther();
  m_input.haveStateLinks = true;
  // Every link comes this way, from a file as well as from the bindings
  requireLinkWeight(sourceId, targetId, weight);

  if (weight < m_config.weightThreshold || weight == 0) {
    m_links.countIgnored(weight);
    return false;
  }
  if (sourceId == targetId && m_config.noSelfLinks) {
    m_links.countSkippedSelfLink(weight);
    return false;
  }

  addNodeIfNew(sourceId);
  addNodeIfNew(targetId);
  return m_links.add(sourceId, targetId, weight);
}

bool Network::addLink(unsigned int sourceId, unsigned int targetId, unsigned long weight)
{
  return addLink(sourceId, targetId, static_cast<double>(weight));
}

bool Network::removeLink(unsigned int sourceId, unsigned int targetId)
{
  m_source.addOther();
  m_input.haveStateLinks = true;
  if (!m_links.isEditable()) {
    m_links.listFactoredLinks();
    finalizeLinks();
  }
  return m_links.remove(sourceId, targetId);
}

void Network::clearLinks()
{
  m_links.release();
}

void Network::clearNodes()
{
  m_nodes.clear();
  m_physNodes.clear();
  m_knownNodeIds.clear();
  m_knownPhysIds.clear();
}

std::pair<Network::NodeMap::iterator, bool> Network::addStateNodeWithAutogeneratedId(unsigned int physId)
{
  unsigned int stateId = m_nodes.empty() ? 0 : m_nodes.maxId() + 1;
  return addStateNode(stateId, physId);
}

std::pair<Network::NodeMap::iterator, bool> Network::addStateNodeWithDeterministicId(LayerNode node, unsigned int numLayersLog2)
{
  // The shift has to fit in 32 bits. Only the layer id was checked (Network.cpp), so a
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
  if (node.node >= maxPhysId) {
    throw std::runtime_error(fmt::format(FMT_STRING("Physical node id {} is too large for matchable multilayer ids: the id is shifted left by {} bits to make room for the layer, so ids must be below {}. Use smaller physical ids, or drop --matchable-multilayer-ids."), node.node, shift, maxPhysId));
  }

  unsigned int stateId = node.node << shift | node.layer;
  return addStateNode(stateId, node.node);
}

unsigned int Network::indexOfId(unsigned int id) const
{
  // The id has to be that of a node, as the index of any other id can be out of range
  const auto& ids = m_links.nodeIds();
  return static_cast<unsigned int>(std::lower_bound(ids.begin(), ids.end(), id) - ids.begin());
}

void Network::finalizeLinks() const
{
  if (m_links.isBuilt())
    return;
  m_links.build(sortedNodeIds());
  compactNodes();
}

void Network::setImplicitLinks(std::unique_ptr<ImplicitLinks::Build> build, unsigned long long numLinks, unsigned int numSelfLinks)
{
  m_links.setFactored(std::move(build), numLinks, numSelfLinks, sortedNodeIds());
  compactNodes();
}

void Network::compactNodes() const
{
  m_nodes.compact();
  m_physNodes.compact();
  m_names.compact();
}

std::vector<unsigned int> Network::sortedNodeIds() const
{
  std::vector<unsigned int> ids;
  ids.reserve(m_nodes.size());
  for (const auto& node : m_nodes)
    ids.push_back(node.first);
  return ids;
}

void Network::useUndirectedLinkView(bool undirected)
{
  if (undirected) {
    m_links.listFactoredLinks();
    finalizeLinks();
  }
  m_links.setUndirectedView(undirected);
}

const StateLinks::Totals& Network::mergedTotals() const
{
  if (!m_links.isEditable())
    finalizeLinks();
  return m_links.totals();
}

unsigned int Network::numAggregatedLinks() const { return mergedTotals().numAggregatedLinks; }
unsigned int Network::numLinks() const { return mergedTotals().numLinks; }
unsigned int Network::numSelfLinks() const { return mergedTotals().numSelfLinks; }
double Network::sumLinkWeight() const { return m_links.totals().sumLinkWeight; }
double Network::sumSelfLinkWeight() const { return m_links.totals().sumSelfLinkWeight; }

std::map<unsigned int, double>& Network::outWeights()
{
  if (!m_links.isEditable())
    finalizeLinks();
  return m_links.outWeights();
}

// --- Files ---

template <typename Read>
InputIdentity Network::readFile(Read read)
{
  // The parser writes straight into the network, so if it fails some of the file can be there
  const NetworkSource sourceBefore = m_source;
  m_source.addOther();
  try {
    auto identity = read();
    m_source = sourceBefore;
    return identity;
  } catch (const InfomapError&) {
    throw;
  } catch (const std::exception& e) {
    throw InfomapError(ExitCode::InputError, e.what());
  }
}

void Network::readInputData(std::string filename, bool accumulate)
{
  if (!accumulate) {
    clear();
  }
  if (filename.empty())
    filename = m_config.networkFile;
  if (filename.empty()) {
    throw std::runtime_error("No input file to read network");
  }
  m_inputIdentity = readFile([&] {
    FileURI { filename };
    m_input.isFromFile = true;
    InputFile file(filename);
    if (input::looksLikeJsonNetwork(file))
      input::parseJsonNetworkInput(file, *this);
    else
      input::parseNetworkInput(file, *this);
    // Before the network is built: this is where a failed read is reported.
    auto identity = file.identity();
    postProcessInputData();
    return identity;
  });
  m_source.addFile(m_inputIdentity);
  printSummary();
}

void Network::postProcessInputData()
{
  const NetworkSource sourceBefore = m_source;
  generateStateNetworkFromMultilayer();

  if (!haveMemoryInput())
    movePhysicalNodesToStateNodes();
  m_layerNodes.compact();
  m_source = sourceBefore;
}

void Network::generateStateNetworkFromMultilayer()
{
  if (m_config.regularized && isMultilayerNetwork() && m_input.haveStateLinks)
    takeLinksAsMultilayerInput();

  const bool haveOtherSettings = m_isExpanded && !expandAlike(m_config, m_expandedWith);
  if (m_multilayerInput.empty() && !haveOtherSettings)
    return;

  // Links between state nodes are summed with those of the expansion, and then nothing tells
  // them apart. So the links there are stay, and only links added since are expanded.
  const bool canExpandAgain = !m_input.haveStateLinks;
  if (!canExpandAgain) {
    m_expandedInput.clear();
    if (haveOtherSettings)
      Console::warn(0, "The links between the layers stay as in the first run, as the network also has links given between state nodes. Build the network again to run it with other multilayer settings.");
  } else {
    startExpansionOver();
  }
  if (m_multilayerInput.layers.empty() && m_multilayerInput.crossLinks.empty())
    return;
  if (m_multilayerInput.isGivenByStateNodes() && !m_config.regularized) {
    restoreLinksFrom(std::move(m_multilayerInput));
    m_multilayerInput.clear();
    return;
  }

  MultilayerInput input = inputToExpand();

  m_haveSimulatedInterLayerLinks = !input.givesLinksBetweenLayers();
  if (m_config.isUndirectedFlow()) {
    // The links between the layers are directed, so the undirdir model is replaced by the
    // directed one. The others keep the links within the layers as given.
    m_input.isDirected = true;
  }
  m_input.isExpanded = true;
  addLinksExpandedFrom(input);

  if (canExpandAgain)
    std::swap(m_expandedInput, m_multilayerInput);
  m_multilayerInput.clear();
  m_expandedWith = m_config;
  m_isExpanded = true;
}

void Network::takeLinksAsMultilayerInput()
{
  // The links within the layers and those between state nodes would be summed, and which of them
  // are from the prior would be lost
  if (m_isExpanded || !m_multilayerInput.empty() || m_layerNodes.size() != m_nodes.size())
    throw std::runtime_error("Regularized multilayer flow requires all links to be given in the same way: within the layers and from a node to itself in another layer (*Intra/*Inter), or between nodes in layers (*Multilayer). Build the network again with one of them.");

  const std::unordered_set<unsigned int> madeForEarlierRun(m_expandedNodes.begin(), m_expandedNodes.end());
  std::vector<LayerNode> nodes; // By index, as the links have them
  nodes.reserve(m_nodes.size());
  for (const auto& it : m_nodes) {
    nodes.push_back({ it.second.layerId, it.second.physicalId });
    if (madeForEarlierRun.count(it.first) == 0)
      m_multilayerInput.stateNodes.push_back(nodes.back());
  }
  forEachLink([&](unsigned int s, unsigned int t, double weight) {
    if (nodes[s].layer == nodes[t].layer)
      m_multilayerInput.layers[nodes[s].layer].add(nodes[s].node, nodes[t].node, weight);
    else
      m_multilayerInput.crossLinks[nodes[s]][nodes[t]] += weight;
  });
  m_input.haveStateLinks = false;
}

void Network::restoreLinksFrom(MultilayerInput input)
{
  for (auto& it : input.layers) {
    it.second.build();
    const auto& links = it.second;
    for (unsigned int s = 0; s < links.numNodes(); ++s) {
      for (const auto e : links.rows().row(s))
        addMultilayerLink({ it.first, links.nodeId(s) }, { it.first, links.nodeId(links.rows().target(e)) }, links.rows().weight(e));
    }
  }
  for (const auto& it : input.crossLinks) {
    for (const auto& link : it.second)
      addMultilayerLink(it.first, link.first, link.second);
  }
  m_isExpanded = false;
  m_input.isExpanded = false;
  m_input.isDirected = false; // which only the expansion sets
  m_haveSimulatedInterLayerLinks = false;
}

void Network::startExpansionOver()
{
  m_expandedInput.add(std::move(m_multilayerInput));
  m_multilayerInput = std::move(m_expandedInput);
  m_expandedInput.clear();
  m_links.clear();
  m_numIntraLayerLinks = 0;
  m_numInterLayerLinks = 0;
  // Only the expansion by layer similarity gives its state nodes weights
  if (m_config.multilayerRelaxByJensenShannonDivergence || m_expandedWith.multilayerRelaxByJensenShannonDivergence)
    m_nodesToWeigh.insert(m_expandedNodes.begin(), m_expandedNodes.end());
}

MultilayerInput Network::inputToExpand()
{
  // The expansion takes its input apart, so a network that can be expanded again keeps a copy
  MultilayerInput input;
  if (m_config.isCLI) {
    std::swap(input, m_multilayerInput);
  } else {
    for (auto& layer : m_multilayerInput.layers)
      layer.second.build();
    input = m_multilayerInput;
  }
  return input;
}

void Network::addLinksExpandedFrom(MultilayerInput& input)
{
  const bool hadStateLinks = m_input.haveStateLinks;
  m_isExpanding = true;
  const auto endExpansion = [&] {
    m_isExpanding = false;
    m_nodesToWeigh.clear();
    // The expansion adds its links between state nodes as well
    m_input.haveStateLinks = hadStateLinks;
  };
  try {
    const auto numLinks = MultilayerExpansion(*this, input, m_config).expand();
    m_numIntraLayerLinks += numLinks.intraLayer;
    m_numInterLayerLinks += numLinks.interLayer;
  } catch (...) {
    endExpansion();
    throw;
  }
  endExpansion();
}

void Network::movePhysicalNodesToStateNodes()
{
  // Only a weight given for the physical node replaces the state node's, so a
  // weight set through addNode(id, weight) survives.
  for (const auto& it : m_physNodes) {
    const auto& physNode = it.second;
    if (physNode.hasWeight) {
      addNode(physNode.physId, physNode.weight);
    } else {
      addNodeIfNew(physNode.physId); // skips the m_nodes lookup for ids the links added
    }
  }
  // The physical nodes now mirror the state nodes 1:1, and nothing reads
  // m_physNodes' contents past this point (only numPhysicalNodes(), which is
  // backed by a counter). Release it to cut the build peak.
  releasePhysicalNodes();
}

void Network::readMetaData(const std::string& filename)
{
  if (!m_metaData.empty()) {
    Console::note(0, "External meta-data '{}' overrides {} meta-data entries already on the network (e.g. embedded JSON 'meta').", filename, m_metaData.size());
  }
  m_metaDataIdentity = readFile([&] {
    InputFile file(filename);
    input::parseMetaDataInput(file, *this);
    return file.identity();
  });
}

void Network::printSummary()
{
  Console::section("Network");
  Console::metric("Input", m_config.networkFile);
  Console::metric("Direction", m_config.isUndirectedClustering() ? "undirected" : "directed");
  if (haveMemoryInput()) {
    Console::metric("Type", isMultilayerNetwork() ? "higher-order multilayer" : "higher-order state");
    Console::metric("State nodes", "{}", numNodes());
    Console::metric("Physical nodes", "{}", numPhysicalNodes());
  } else if (m_bipartiteStartId > 0) {
    Console::metric("Type", "bipartite first-order");
    Console::metric("Bipartite start id", "{}", m_bipartiteStartId);
    Console::metric("Nodes", "{}", numNodes());
  } else {
    Console::metric("Type", "first-order");
    Console::metric("Nodes", "{}", numNodes());
  }
  if (isMultilayerNetwork()) {
    Console::metric("Layers", "{}", m_layers.size());
    Console::metric("Layer links", "{} ({} intra, {} inter)", m_numIntraLayerLinks + m_numInterLayerLinks, m_numIntraLayerLinks, m_numInterLayerLinks);
  }
  Console::metric("Links", "{}", numLinks());
  const auto& totals = m_links.totals();
  Console::metric("Total weight", "{:g}", totals.linkWeightAdded);
  if (totals.numLinksIgnored > 0) {
    const double totalWeight = totals.linkWeightIgnored + totals.linkWeightAdded;
    // Links of zero weight only have no share of the weight to show.
    const std::string share = totalWeight > 0.0 ? fmt::format(FMT_STRING(" ({})"), Console::percent(totals.linkWeightIgnored / totalWeight * 100)) : "";
    Console::metric("Ignored by threshold", "{} links, weight {:g}{}", totals.numLinksIgnored, totals.linkWeightIgnored, share);
  }
}

void Network::addMultilayerLink(LayerNode source, LayerNode target, double weight)
{
  m_source.addOther();
  m_input.askedForHigherOrder = true;
  // A negative weight is not a light link to ignore: addLink() refuses it.
  if (weight >= 0 && weight < m_config.weightThreshold) {
    m_links.countIgnored(weight);
    return;
  }
  const unsigned int sourceState = addMultilayerNode(source);
  const unsigned int targetState = addMultilayerNode(target);
  addMultilayerLink(sourceState, source, targetState, target, weight);
}

void Network::addMultilayerLink(unsigned int sourceState, LayerNode source, unsigned int targetState, LayerNode target, double weight)
{
  if (source.layer == target.layer) {
    ++m_numIntraLayerLinks;
  } else {
    ++m_numInterLayerLinks;
  }

  addLink(sourceState, targetState, weight);
}

void Network::addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight)
{
  m_source.addOther();
  m_input.askedForHigherOrder = true;
  m_multilayerInput.layers[layer].add(n1, n2, weight);
  addPhysicalNodeIfNew(n1);
  addPhysicalNodeIfNew(n2);
}

void Network::addMultilayerInterLink(LayerNode source, unsigned int targetLayer, double interWeight)
{
  m_source.addOther();
  if (source.layer == targetLayer) {
    throw std::runtime_error(fmt::format(FMT_STRING("Inter-layer link (layer1, node, layer2): {}, {}, {} must have layer1 != layer2"), source.layer, source.node, targetLayer));
  }
  m_input.askedForHigherOrder = true;
  auto& interLinks = m_multilayerInput.interLinks[source];
  auto it = interLinks.find(targetLayer);

  if (it == interLinks.end()) {
    ++m_numInterLayerLinks;
  }
  interLinks[targetLayer] += interWeight;
}

unsigned int Network::registerMultilayerNode(StateNode& stateNode, LayerNode node, double weight)
{
  stateNode.layerId = node.layer;
  stateNode.weight = weight;
  m_layerNodes.add(node, stateNode.id);
  m_layers.insert(node.layer);
  return stateNode.id;
}

unsigned int Network::addMultilayerNode(LayerNode node, double weight)
{
  m_input.askedForHigherOrder = true;
  if (const auto* stateId = m_layerNodes.findIndexed(node)) {
    if (!m_nodesToWeigh.empty() && m_nodesToWeigh.erase(*stateId) > 0)
      addStateNode(StateNode(*stateId, node.node)).first->second.weight = weight;
    return *stateId;
  }

  const bool matchableMultilayerIds = m_config.matchableMultilayerIds != 0;
  if (matchableMultilayerIds && node.layer > m_config.matchableMultilayerIds) {
    throw std::runtime_error(fmt::format(FMT_STRING("Cannot add node with layer {} to network with matchable multilayer ids using largest layer id {}"), node.layer, m_config.matchableMultilayerIds));
  }

  const auto added = matchableMultilayerIds
      ? addStateNodeWithDeterministicId(node, m_multilayerStateIdBitShift)
      : addStateNodeWithAutogeneratedId(node.node);
  if (m_isExpanding)
    m_expandedNodes.push_back(added.first->second.id);
  return registerMultilayerNode(added.first->second, node, weight);
}

unsigned int Network::addMultilayerNode(unsigned int stateId, LayerNode node, double weight, std::string name)
{
  m_input.askedForHigherOrder = true;
  if (const auto* existingStateId = m_layerNodes.findIndexed(node)) {
    return *existingStateId;
  }
  const auto added = addStateNode(stateId, node.node, std::move(name));
  return registerMultilayerNode(added.first->second, node, weight);
}

void Network::addInitialPartitionPath(unsigned int nodeId, const Path& path, TreeLeafIdType idType)
{
  m_initialPartitionPaths.push_back(TreePath { nodeId, path, idType });
}

void Network::addMetaData(unsigned int nodeId, int meta)
{
  std::vector<int> metaData(1, meta);
  addMetaData(nodeId, metaData);
}

void Network::addMetaData(unsigned int nodeId, const std::vector<int>& metaData)
{
  if (m_numMetaDataColumns != 0 && metaData.size() != m_numMetaDataColumns) {
    throw std::runtime_error(fmt::format(FMT_STRING("Must have same number of dimensions in meta data, error trying to add meta data '{}' on node {}."), text::stringify(metaData, ","), nodeId));
  }
  m_source.addOther();
  m_numMetaDataColumns = static_cast<unsigned int>(metaData.size());
  m_metaData[nodeId] = metaData;
}

void Network::setMetaData(std::map<unsigned int, std::vector<int>> metaData)
{
  m_metaData = std::move(metaData);
  m_numMetaDataColumns = m_metaData.empty() ? 0 : static_cast<unsigned int>(m_metaData.begin()->second.size());
}

} // namespace infomap
