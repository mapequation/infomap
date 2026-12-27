/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FactoredExpansion.h"
#include "MultilayerExpansion.h"
#include "Network.h"
#include "../config/Config.h"
#include "../utils/Console.h"
#include "../utils/Log.h"

#include <algorithm>
#include <numeric>
#include <unordered_map>

namespace infomap {

namespace {
  constexpr unsigned int noStateId = std::numeric_limits<unsigned int>::max();
}

FactoredExpansion::FactoredExpansion(Network& network, std::map<unsigned int, LayerLinks>& layers, const Config& config)
    : m_network(network), m_config(config), m_build(std::make_unique<ImplicitLinks::Build>())
{
  m_layers.reserve(layers.size());
  for (auto& layer : layers)
    m_layers.push_back({ layer.first, &layer.second, {}, std::vector<unsigned int>(layer.second.numNodes(), noStateId) });
}

bool FactoredExpansion::expand()
{
  if (!isSupported() || dropsSelfLinks())
    return false;
  gatherPhysicalNodes();
  if (dropsLightLinks())
    return false;

  // Each node of each layer gets a state node of its own, unless one that was entered
  // before has its id
  const bool canShareStateNodes = m_network.numNodes() > 0;
  addStateNodes();
  addNodeGroups();
  if (canShareStateNodes && haveSharedStateNodes())
    return false;
  std::vector<PhysicalNode>().swap(m_physNodes);
  moveLinks();

  Console::detail(1, "keeping the simulated inter-layer links of the state network in factored form");
  Log(1) << std::flush;
  m_network.setImplicitLinks(std::move(m_build), m_numLinks, m_numSelfLinks);
  return true;
}

bool FactoredExpansion::isSupported() const
{
  const double relaxRate = m_config.multilayerRelaxRate;
  if (!(relaxRate >= 0.0 && relaxRate <= 1.0) || m_config.multilayerRelaxToSelf || m_config.weightThreshold > 0)
    return false;
  if (m_config.multilayerRelaxLimit >= 0 || m_config.multilayerRelaxLimitUp >= 0 || m_config.multilayerRelaxLimitDown >= 0)
    return false;
  // The flow on the factored form is only there for the directed model, which is also what
  // undirected flow runs as on these links
  if (m_config.flowModel != FlowModel::directed && !m_config.isUndirectedFlow())
    return false;
  // Links the network has already would have to be merged with those the form stands for
  return !m_layers.empty() && !m_network.haveStoredLinks();
}

bool FactoredExpansion::dropsSelfLinks() const
{
  // The expansion then drops the link from a state node to itself, but keeps the links
  // that it relaxes along
  if (!m_config.noSelfLinks)
    return false;
  return std::any_of(m_layers.begin(), m_layers.end(), [](const Layer& layer) {
    for (unsigned int node = 0; node < layer.links->numNodes(); ++node) {
      if (layer.links->hasLink(node, node))
        return true;
    }
    return false;
  });
}

void FactoredExpansion::gatherPhysicalNodes()
{
  std::unordered_map<unsigned int, unsigned int> indexById;
  for (unsigned int l = 0; l < m_layers.size(); ++l) {
    const auto& links = *m_layers[l].links;
    const auto& rows = links.rows();
    m_layers[l].physIndices.reserve(links.numNodes());
    for (unsigned int node = 0; node < links.numNodes(); ++node) {
      const auto inserted = indexById.emplace(links.nodeId(node), static_cast<unsigned int>(m_physNodes.size()));
      if (inserted.second)
        m_physNodes.emplace_back();
      m_layers[l].physIndices.push_back(inserted.first->second);
      if (rows.outDegree(node) == 0)
        continue;

      auto& physNode = m_physNodes[inserted.first->second];
      physNode.sumOutWeight += links.outWeight(node);
      physNode.outDegree += rows.outDegree(node);
      physNode.rows.emplace_back(l, node);
      for (unsigned int e = rows.rowBegin(node); e < rows.rowEnd(node); ++e)
        physNode.minWeight = std::min(physNode.minWeight, rows.weight(e));
    }
  }
}

bool FactoredExpansion::dropsLightLinks() const
{
  const double relaxRate = m_config.multilayerRelaxRate;
  for (const auto& layer : m_layers) {
    const auto& rows = layer.links->rows();
    for (unsigned int node = 0; node < layer.links->numNodes(); ++node) {
      const auto& physNode = m_physNodes[layer.physIndices[node]];
      if (physNode.sumOutWeight <= 0)
        continue;
      const double relaxScale = relaxRate / physNode.sumOutWeight;
      if (relaxScale * physNode.minWeight >= minExpandedWeight)
        continue;
      if (relaxRate > 0.0)
        return true;
      // Without relaxation a state node has the links of its own layer only
      for (unsigned int e = rows.rowBegin(node); e < rows.rowEnd(node); ++e) {
        if ((relaxScale + (1.0 - relaxRate) / layer.links->outWeight(node)) * rows.weight(e) < minExpandedWeight)
          return true;
      }
    }
  }
  return false;
}

void FactoredExpansion::addStateNodes()
{
  // In the order that the expansion link by link creates them: each node of each layer,
  // followed by its neighbours in all layers
  for (auto& layer : m_layers) {
    for (unsigned int node = 0; node < layer.links->numNodes(); ++node) {
      stateIdOf(layer, node);
      auto& physNode = m_physNodes[layer.physIndices[node]];
      if (physNode.sumOutWeight <= 0)
        continue;
      addTargetsOf(physNode);
      addScales(layer, node, physNode);
    }
  }
}

unsigned int FactoredExpansion::stateIdOf(Layer& layer, unsigned int node)
{
  auto& stateId = layer.stateIds[node];
  if (stateId == noStateId)
    stateId = m_network.addMultilayerNode(layer.id, layer.links->nodeId(node));
  return stateId;
}

void FactoredExpansion::addTargetsOf(PhysicalNode& physNode)
{
  if (physNode.haveTargets)
    return;
  physNode.haveTargets = true;
  for (const auto& row : physNode.rows) {
    auto& layer = m_layers[row.first];
    const auto& rows = layer.links->rows();
    for (unsigned int e = rows.rowBegin(row.second); e < rows.rowEnd(row.second); ++e)
      stateIdOf(layer, rows.target(e));
  }
}

void FactoredExpansion::addScales(const Layer& layer, unsigned int node, const PhysicalNode& physNode)
{
  const double relaxRate = m_config.multilayerRelaxRate;
  const unsigned int ownDegree = layer.links->rows().outDegree(node);
  if (relaxRate > 0.0) {
    m_numLinks += physNode.outDegree;
  } else if (ownDegree > 0) {
    m_numLinks += ownDegree;
  } else {
    return;
  }
  if (layer.links->hasLink(node, node))
    ++m_numSelfLinks;
  const double intraScale = ownDegree > 0 ? (1.0 - relaxRate) / layer.links->outWeight(node) : 0.0;
  m_build->nodeScales.push_back({ layer.stateIds[node], intraScale, relaxRate / physNode.sumOutWeight });
}

void FactoredExpansion::addNodeGroups()
{
  m_build->nodeGroups.reserve(m_network.numNodes());
  for (const auto& layer : m_network.layerNodeToStateId()) {
    for (const auto& physAndStateId : layer.second)
      m_build->nodeGroups.push_back({ physAndStateId.first, physAndStateId.second });
  }
}

bool FactoredExpansion::haveSharedStateNodes() const
{
  std::vector<unsigned int> stateIds;
  stateIds.reserve(m_build->nodeGroups.size());
  for (const auto& nodeGroup : m_build->nodeGroups)
    stateIds.push_back(nodeGroup.id);
  std::sort(stateIds.begin(), stateIds.end());
  return std::adjacent_find(stateIds.begin(), stateIds.end()) != stateIds.end();
}

void FactoredExpansion::moveLinks()
{
  const auto numIntraLinks = std::accumulate(m_layers.begin(), m_layers.end(), std::size_t { 0 }, [](std::size_t sum, const Layer& layer) { return sum + layer.links->rows().numLinks(); });
  m_build->intraLinks.reserve(numIntraLinks);

  for (auto& layer : m_layers) {
    const auto& rows = layer.links->rows();
    for (unsigned int node = 0; node < layer.links->numNodes(); ++node) {
      for (unsigned int e = rows.rowBegin(node); e < rows.rowEnd(node); ++e)
        m_build->intraLinks.push_back({ layer.stateIds[node], layer.stateIds[rows.target(e)], rows.weight(e) });
    }
    *layer.links = LayerLinks();
    layer = Layer();
  }
}

} // namespace infomap
