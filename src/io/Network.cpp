/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Network.h"
#include "InfomapError.h"
#include "NetworkBuilder.h"
#include "../utils/Log.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <cmath>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace infomap {

void Network::init()
{
  updateDerivedConfig();
}

void Network::updateDerivedConfig()
{
  m_multilayerStateIdBitShift = m_config.matchableMultilayerIds == 0
      ? 0
      : static_cast<unsigned int>(std::ceil(std::log2(m_config.matchableMultilayerIds)));
}

void Network::clear()
{
  StateNetwork::clear();
  m_networks.clear();
  m_interLinks.clear();
  m_layerNodeToStateId.clear();
  m_stateIdByLayerNode.clear();
  m_layers.clear();
  m_numInterLayerLinks = 0;
  m_numIntraLayerLinks = 0;
  m_haveSimulatedInterLayerLinks = false;

  // Bipartite
  m_bipartiteStartId = 0;

  // Meta data
  m_metaData.clear();
  m_numMetaDataColumns = 0;

  // Embedded initial partition
  m_initialPartitionPaths.clear();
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
  try {
    m_inputIdentity = buildNetworkFromInput(*this, filename);
  } catch (const InfomapError&) {
    throw;
  } catch (const std::exception& e) {
    throw InfomapError(ExitCode::InputError, e.what());
  }
  printSummary();
}

void Network::postProcessInputData()
{
  if (!m_networks.empty()) {
    generateStateNetworkFromMultilayer();
  }

  if (!haveMemoryInput()) {
    // If no memory input, add physical nodes as state nodes to not miss unconnected nodes.
    // Only a weight given for the physical node replaces the state node's, so a
    // weight set through addNode(id, weight) survives (#1183).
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
    m_physNodes.clear();
    m_knownPhysIds.clear();
  }
}

void Network::readMetaData(const std::string& filename)
{
  if (!m_metaData.empty()) {
    Console::note(0, "External meta-data '{}' overrides {} meta-data entries already on the network (e.g. embedded JSON 'meta').", filename, m_metaData.size());
  }
  try {
    m_metaDataIdentity = buildMetaDataFromInput(*this, filename);
  } catch (const InfomapError&) {
    throw;
  } catch (const std::exception& e) {
    throw InfomapError(ExitCode::InputError, e.what());
  }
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
  console.metric("Total weight", fmt::format(FMT_STRING("{:g}"), m_totals.linkWeightAdded));
  if (m_totals.numLinksIgnored > 0) {
    const double totalWeight = m_totals.linkWeightIgnored + m_totals.linkWeightAdded;
    // Links of zero weight only have no share of the weight to show.
    const std::string share = totalWeight > 0.0 ? fmt::format(FMT_STRING(" ({})"), Console::percent(m_totals.linkWeightIgnored / totalWeight * 100)) : "";
    console.metric("Ignored by threshold", fmt::format(FMT_STRING("{} links, weight {:g}{}"), m_totals.numLinksIgnored, m_totals.linkWeightIgnored, share));
  }
}

void Network::addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight)
{
  m_higherOrderInputMethodCalled = true;
  // A negative weight is not a light link to ignore: addLink() refuses it.
  if (weight >= 0 && weight < m_config.weightThreshold) {
    ++m_totals.numLinksIgnored;
    m_totals.linkWeightIgnored += weight;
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

  // The main expanded network builds through the flat buffer (mode A), exactly
  // like ordinary/state networks: this is a write-only sink during expansion
  // (the only main-map read was already dead code) and during explicit
  // *Multilayer parsing, so aggregation can be deferred to finalizeLinks()
  // instead of paying a per-source std::map. Mode is left at its default (A);
  // only the transient per-layer networks stay mode B (see addMultilayerIntraLink).
  addLink(stateId1, stateId2, weight);
}

void Network::addMultilayerLinks(const std::vector<unsigned int>& sourceLayerIds,
                                 const std::vector<unsigned int>& sourceNodeIds,
                                 const std::vector<unsigned int>& targetLayerIds,
                                 const std::vector<unsigned int>& targetNodeIds,
                                 const std::vector<double>& weights)
{
  if (sourceLayerIds.size() != sourceNodeIds.size() || sourceLayerIds.size() != targetLayerIds.size() || sourceLayerIds.size() != targetNodeIds.size() || sourceLayerIds.size() != weights.size()) {
    throw std::invalid_argument("sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, and weights must have the same length");
  }

  for (std::size_t i = 0; i < sourceLayerIds.size(); ++i) {
    addMultilayerLink(sourceLayerIds[i], sourceNodeIds[i], targetLayerIds[i], targetNodeIds[i], weights[i]);
  }
}

void Network::simulateInterLayerLinks()
{
}

void Network::addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight)
{
  m_higherOrderInputMethodCalled = true;
  // The main network gets its expansion links later and builds via the flat
  // buffer (mode A) like ordinary/state networks, so it is left at its default
  // mode. Only the transient per-layer network stays mode B: its nested map +
  // outWeights are read directly during expansion, so set before addLink so it
  // does not enter the buffer path.
  auto& layerNetwork = m_networks[layer];
  // Through the flat buffer: the expansion turns it into the nested map it reads
  // (generateStateNetworkFromMultilayer), and counts the distinct links there.
  layerNetwork.m_keepArrivalOutWeights = true;
  if (layerNetwork.addLink(n1, n2, weight)) {
    m_maxNodeIdInIntraLayerNetworks = std::max(m_maxNodeIdInIntraLayerNetworks, std::max(n1, n2));
  }
  addPhysicalNodeIfNew(n1);
  addPhysicalNodeIfNew(n2);
}

void Network::addMultilayerIntraLinks(const std::vector<unsigned int>& layerIds,
                                      const std::vector<unsigned int>& sourceNodeIds,
                                      const std::vector<unsigned int>& targetNodeIds,
                                      const std::vector<double>& weights)
{
  if (layerIds.size() != sourceNodeIds.size() || layerIds.size() != targetNodeIds.size() || layerIds.size() != weights.size()) {
    throw std::invalid_argument("layerIds, sourceNodeIds, targetNodeIds, and weights must have the same length");
  }

  for (std::size_t i = 0; i < layerIds.size(); ++i) {
    addMultilayerIntraLink(layerIds[i], sourceNodeIds[i], targetNodeIds[i], weights[i]);
  }
}

void Network::addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight)
{
  if (layer1 == layer2) {
    throw std::runtime_error(fmt::format(FMT_STRING("Inter-layer link (layer1, node, layer2): {}, {}, {} must have layer1 != layer2"), layer1, n, layer2));
  }
  m_higherOrderInputMethodCalled = true;
  // Inter-layer links are buffered in m_interLinks and only realized on the main
  // network during expansion, which builds via the flat buffer (mode A). The main
  // network is left at its default mode here. (File input expands before any
  // numLinks() read; an in-memory numLinks() read before expansion just finalizes
  // an empty buffer, which the first expansion addLink re-opens via reopenLinks().)
  auto& interLinks = m_interLinks[LayerNode(layer1, n)];
  auto it = interLinks.find(layer2);

  if (it == interLinks.end()) {
    ++m_numInterLayerLinks;
  }
  interLinks[layer2] += interWeight;
}

void Network::addMultilayerInterLinks(const std::vector<unsigned int>& sourceLayerIds,
                                      const std::vector<unsigned int>& nodeIds,
                                      const std::vector<unsigned int>& targetLayerIds,
                                      const std::vector<double>& weights)
{
  if (sourceLayerIds.size() != nodeIds.size() || sourceLayerIds.size() != targetLayerIds.size() || sourceLayerIds.size() != weights.size()) {
    throw std::invalid_argument("sourceLayerIds, nodeIds, targetLayerIds, and weights must have the same length");
  }

  for (std::size_t i = 0; i < sourceLayerIds.size(); ++i) {
    addMultilayerInterLink(sourceLayerIds[i], nodeIds[i], targetLayerIds[i], weights[i]);
  }
}

const unsigned int* Network::findMultilayerNode(unsigned int layerId, unsigned int physicalId) const
{
  const auto stateId = m_stateIdByLayerNode.find(layerNodeKey(layerId, physicalId));
  return stateId != m_stateIdByLayerNode.end() ? &stateId->second : nullptr;
}

unsigned int Network::registerMultilayerNode(StateNode& stateNode, unsigned int layerId, unsigned int physicalId, double weight)
{
  stateNode.layerId = layerId;
  stateNode.weight = weight;
  m_layerNodeToStateId[layerId][physicalId] = stateNode.id;
  m_stateIdByLayerNode.emplace(layerNodeKey(layerId, physicalId), stateNode.id);
  m_layers.insert(layerId);
  return stateNode.id;
}

unsigned int Network::addMultilayerNode(unsigned int layerId, unsigned int physicalId, double weight)
{
  m_higherOrderInputMethodCalled = true;
  if (const auto* stateId = findMultilayerNode(layerId, physicalId)) {
    return *stateId;
  }

  const bool matchableMultilayerIds = m_config.matchableMultilayerIds != 0;
  if (matchableMultilayerIds && layerId > m_config.matchableMultilayerIds) {
    throw std::runtime_error(fmt::format(FMT_STRING("Cannot add node with layer {} to network with matchable multilayer ids using largest layer id {}"), layerId, m_config.matchableMultilayerIds));
  }

  const auto node = matchableMultilayerIds
      ? addStateNodeWithDeterministicId(physicalId, layerId, m_multilayerStateIdBitShift)
      : addStateNodeWithAutogeneratedId(physicalId);
  return registerMultilayerNode(node.first->second, layerId, physicalId, weight);
}

unsigned int Network::addMultilayerNode(unsigned int stateId, unsigned int layerId, unsigned int physicalId, double weight)
{
  return addMultilayerNode(stateId, layerId, physicalId, weight, std::string());
}

unsigned int Network::addMultilayerNode(unsigned int stateId, unsigned int layerId, unsigned int physicalId, double weight, std::string name)
{
  m_higherOrderInputMethodCalled = true;
  if (const auto* existingStateId = findMultilayerNode(layerId, physicalId)) {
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
  m_metaData[nodeId] = metaData;
  if (m_numMetaDataColumns == 0) {
    m_numMetaDataColumns = static_cast<unsigned int>(metaData.size());
  } else if (metaData.size() != m_numMetaDataColumns) {
    throw std::runtime_error(fmt::format(FMT_STRING("Must have same number of dimensions in meta data, error trying to add meta data '{}' on node {}."), io::stringify(metaData, ","), nodeId));
  }
}

} // namespace infomap
