/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Network.h"
#include "../utils/InfomapError.h"
#include "NetworkBuilder.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace infomap {

void Network::setConfig(const Config& config)
{
  m_config = config;
  m_weightThreshold = config.weightThreshold;
  m_skipSelfLinks = config.noSelfLinks;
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
    forEachLink([&](unsigned int, unsigned int, double weight, double) { haveLighterLink = haveLighterLink || weight < weightThreshold; });
  return haveLighterLink;
}

void Network::clear()
{
  StateNetwork::clear();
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
  m_inputIdentity = readFile([&] { return buildNetworkFromInput(*this, filename); });
  m_source.addFile(m_inputIdentity);
  printSummary();
}

void Network::postProcessInputData()
{
  const NetworkSource sourceBefore = m_source;
  generateStateNetworkFromMultilayer();

  if (!haveMemoryInput()) {
    // If no memory input, add physical nodes as state nodes to not miss unconnected nodes.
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

  // The expansion takes its input apart
  MultilayerInput input;
  if (m_config.isCLI) {
    std::swap(input, m_multilayerInput);
  } else {
    for (auto& layer : m_multilayerInput.layers)
      layer.second.build();
    input = m_multilayerInput;
  }

  m_haveSimulatedInterLayerLinks = !input.givesLinksBetweenLayers();
  if (m_config.isUndirectedFlow()) {
    // The links between the layers are directed, so the undirdir model is replaced by the
    // directed one. The others keep the links within the layers as given.
    m_input.isDirected = true;
  }
  m_input.isExpanded = true;
  m_isExpanding = true;
  const auto endExpansion = [&] {
    m_isExpanding = false;
    m_nodesToWeigh.clear();
    // The expansion adds its links between state nodes as well
    m_input.haveStateLinks = !canExpandAgain;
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
    nodes.emplace_back(it.second.layerId, it.second.physicalId);
    if (madeForEarlierRun.count(it.first) == 0)
      m_multilayerInput.stateNodes.push_back(nodes.back());
  }
  forEachLink([&](unsigned int s, unsigned int t, double weight, double) {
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
        addMultilayerLink(it.first, links.nodeId(s), it.first, links.nodeId(links.rows().target(e)), links.rows().weight(e));
    }
  }
  for (const auto& it : input.crossLinks) {
    for (const auto& link : it.second)
      addMultilayerLink(it.first.layer, it.first.node, link.first.layer, link.first.node, link.second);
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

void Network::readMetaData(const std::string& filename)
{
  if (!m_metaData.empty()) {
    Console::note(0, "External meta-data '{}' overrides {} meta-data entries already on the network (e.g. embedded JSON 'meta').", filename, m_metaData.size());
  }
  m_metaDataIdentity = readFile([&] { return buildMetaDataFromInput(*this, filename); });
}

void Network::printSummary()
{
  Console console;
  console.section("Network");
  console.metric("Input", m_config.networkFile);
  console.metric("Direction", m_config.isUndirectedClustering() ? "undirected" : "directed");
  if (haveMemoryInput()) {
    console.metric("Type", isMultilayerNetwork() ? "higher-order multilayer" : "higher-order state");
    console.metric("State nodes", fmt::to_string(numNodes()));
    console.metric("Physical nodes", fmt::to_string(numPhysicalNodes()));
  } else if (m_bipartiteStartId > 0) {
    console.metric("Type", "bipartite first-order");
    console.metric("Bipartite start id", fmt::to_string(m_bipartiteStartId));
    console.metric("Nodes", fmt::to_string(numNodes()));
  } else {
    console.metric("Type", "first-order");
    console.metric("Nodes", fmt::to_string(numNodes()));
  }
  if (isMultilayerNetwork()) {
    console.metric("Layers", fmt::to_string(m_layers.size()));
    console.metric("Layer links", fmt::format(FMT_STRING("{} ({} intra, {} inter)"), m_numIntraLayerLinks + m_numInterLayerLinks, m_numIntraLayerLinks, m_numInterLayerLinks));
  }
  console.metric("Links", fmt::to_string(numLinks()));
  const auto& totals = m_links.totals();
  console.metric("Total weight", fmt::format(FMT_STRING("{:g}"), totals.linkWeightAdded));
  if (totals.numLinksIgnored > 0) {
    const double totalWeight = totals.linkWeightIgnored + totals.linkWeightAdded;
    // Links of zero weight only have no share of the weight to show.
    const std::string share = totalWeight > 0.0 ? fmt::format(FMT_STRING(" ({})"), Console::percent(totals.linkWeightIgnored / totalWeight * 100)) : "";
    console.metric("Ignored by threshold", fmt::format(FMT_STRING("{} links, weight {:g}{}"), totals.numLinksIgnored, totals.linkWeightIgnored, share));
  }
}

void Network::addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight)
{
  m_source.addOther();
  m_input.askedForHigherOrder = true;
  // A negative weight is not a light link to ignore: addLink() refuses it.
  if (weight >= 0 && weight < m_config.weightThreshold) {
    m_links.countIgnored(weight);
    return;
  }
  unsigned int stateId1 = addMultilayerNode(layer1, n1);
  unsigned int stateId2 = addMultilayerNode(layer2, n2);
  addMultilayerLink(stateId1, layer1, n1, stateId2, layer2, n2, weight);
}

void Network::addMultilayerLink(unsigned int stateId1, unsigned int layer1, unsigned int, unsigned int stateId2, unsigned int layer2, unsigned int, double weight)
{
  if (layer1 == layer2) {
    ++m_numIntraLayerLinks;
  } else {
    ++m_numInterLayerLinks;
  }

  addLink(stateId1, stateId2, weight);
}

void Network::addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight)
{
  m_source.addOther();
  m_input.askedForHigherOrder = true;
  m_multilayerInput.layers[layer].add(n1, n2, weight);
  addPhysicalNodeIfNew(n1);
  addPhysicalNodeIfNew(n2);
}

void Network::addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight)
{
  m_source.addOther();
  if (layer1 == layer2) {
    throw std::runtime_error(fmt::format(FMT_STRING("Inter-layer link (layer1, node, layer2): {}, {}, {} must have layer1 != layer2"), layer1, n, layer2));
  }
  m_input.askedForHigherOrder = true;
  auto& interLinks = m_multilayerInput.interLinks[LayerNode(layer1, n)];
  auto it = interLinks.find(layer2);

  if (it == interLinks.end()) {
    ++m_numInterLayerLinks;
  }
  interLinks[layer2] += interWeight;
}

unsigned int Network::registerMultilayerNode(StateNode& stateNode, unsigned int layerId, unsigned int physicalId, double weight)
{
  stateNode.layerId = layerId;
  stateNode.weight = weight;
  m_layerNodes.add(layerId, physicalId, stateNode.id);
  m_layers.insert(layerId);
  return stateNode.id;
}

unsigned int Network::addMultilayerNode(unsigned int layerId, unsigned int physicalId, double weight)
{
  m_input.askedForHigherOrder = true;
  if (const auto* stateId = m_layerNodes.findIndexed(layerId, physicalId)) {
    if (!m_nodesToWeigh.empty() && m_nodesToWeigh.erase(*stateId) > 0)
      addStateNode(StateNode(*stateId, physicalId)).first->second.weight = weight;
    return *stateId;
  }

  const bool matchableMultilayerIds = m_config.matchableMultilayerIds != 0;
  if (matchableMultilayerIds && layerId > m_config.matchableMultilayerIds) {
    throw std::runtime_error(fmt::format(FMT_STRING("Cannot add node with layer {} to network with matchable multilayer ids using largest layer id {}"), layerId, m_config.matchableMultilayerIds));
  }

  const auto node = matchableMultilayerIds
      ? addStateNodeWithDeterministicId(physicalId, layerId, m_multilayerStateIdBitShift)
      : addStateNodeWithAutogeneratedId(physicalId);
  if (m_isExpanding)
    m_expandedNodes.push_back(node.first->second.id);
  return registerMultilayerNode(node.first->second, layerId, physicalId, weight);
}

unsigned int Network::addMultilayerNode(unsigned int stateId, unsigned int layerId, unsigned int physicalId, double weight)
{
  return addMultilayerNode(stateId, layerId, physicalId, weight, std::string());
}

unsigned int Network::addMultilayerNode(unsigned int stateId, unsigned int layerId, unsigned int physicalId, double weight, std::string name)
{
  m_input.askedForHigherOrder = true;
  if (const auto* existingStateId = m_layerNodes.findIndexed(layerId, physicalId)) {
    return *existingStateId;
  }
  const auto node = addStateNode(stateId, physicalId, std::move(name));
  return registerMultilayerNode(node.first->second, layerId, physicalId, weight);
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
