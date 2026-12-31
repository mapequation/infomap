/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RegularizedMultilayerMapEquation.h"
#include "../core/InfoNode.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace infomap {

// ===================================================
// Init
// ===================================================

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  initPartitionLayerTeleFlowData(nodes);
  BaseEquation::initPartition(nodes, moduleFlowData);
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::initPartitionLayerTeleFlowData(std::vector<InfoNode*>& nodes)
{
  m_moduleLayerTeleFlowData.clear();
  m_moduleLayerTeleFlowData.resize(nodes.size());

  for (auto& n : nodes) {
    InfoNode& node = *n;
    addLayerTeleFlow(node.index, this->tree().extras(node).layerTeleFlowData);
  }
}

// ===================================================
// Codelength
// ===================================================

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, Delta& oldModuleDelta, Delta& newModuleDelta)
{
  BaseEquation::addTeleportationFlow(current, moduleFlowData, oldModuleDelta, newModuleDelta);

  addTeleportationWithinLayers<true>(current, oldModuleDelta.module, oldModuleDelta.deltaEnter, oldModuleDelta.deltaExit);
  addTeleportationWithinLayers<false>(current, newModuleDelta.module, newModuleDelta.deltaEnter, newModuleDelta.deltaExit);
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<Delta>& moduleDeltaFlow)
{
  BaseEquation::addTeleportationFlow(current, moduleFlowData, moduleDeltaFlow);

  for (const Delta& moduleDelta : moduleDeltaFlow) {
    const unsigned int moduleIndex = moduleDelta.module;
    double deltaEnter = 0;
    double deltaExit = 0;

    if (moduleIndex == current.index)
      addTeleportationWithinLayers<true>(current, moduleIndex, deltaEnter, deltaExit);
    else
      addTeleportationWithinLayers<false>(current, moduleIndex, deltaEnter, deltaExit);
    moduleDeltaFlow.add(moduleIndex, Delta(moduleIndex, deltaExit, deltaEnter));
  }
}

// ===================================================
// Consolidation
// ===================================================

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::updateCodelengthOnMovingNode(InfoNode& current,
                                                                                         Delta& oldModuleDelta,
                                                                                         Delta& newModuleDelta,
                                                                                         std::vector<ModuleFlowData>& moduleFlowData,
                                                                                         std::vector<unsigned int>& moduleMembers)
{
  BaseEquation::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  removeLayerTeleFlow(oldModuleDelta.module, this->tree().extras(current).layerTeleFlowData);
  addLayerTeleFlow(newModuleDelta.module, this->tree().extras(current).layerTeleFlowData);
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::addLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData)
{
  Layers& moduleLayers = m_moduleLayerTeleFlowData[moduleIndex];
  if (moduleLayers.empty()) {
    moduleLayers = layerTeleFlowData;
    return;
  }
  const auto numLayers = static_cast<Layers::difference_type>(moduleLayers.size());
  auto position = moduleLayers.begin();
  for (const auto& layerData : layerTeleFlowData) {
    const auto end = moduleLayers.begin() + numLayers;
    position = positionOf(position, end, layerData.layerId);
    if (position != end && position->layerId == layerData.layerId) {
      *position += layerData;
      continue;
    }
    // The layers that the module lacks are put last, and then in order
    const auto index = position - moduleLayers.begin();
    moduleLayers.push_back(layerData);
    position = moduleLayers.begin() + index;
  }
  std::inplace_merge(moduleLayers.begin(), moduleLayers.begin() + numLayers, moduleLayers.end(), [](const LayerTeleFlowData& a, const LayerTeleFlowData& b) { return a.layerId < b.layerId; });
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::removeLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData)
{
  Layers& moduleLayers = m_moduleLayerTeleFlowData[moduleIndex];
  auto position = moduleLayers.begin();
  for (const auto& layerData : layerTeleFlowData) {
    position = positionOf(position, moduleLayers.end(), layerData.layerId);
    if (position == moduleLayers.end() || position->layerId != layerData.layerId)
      throw std::length_error("Couldn't find old module layer teleport data.");
    *position -= layerData;
  }
  moduleLayers.erase(std::remove_if(moduleLayers.begin(), moduleLayers.end(), [](const LayerTeleFlowData& layer) { return layer.isEmpty(); }), moduleLayers.end());
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::consolidateModules(std::vector<InfoNode*>& modules)
{
  BaseEquation::consolidateModules(modules);

  for (unsigned int moduleIndex = 0; moduleIndex < modules.size(); ++moduleIndex) {
    if (modules[moduleIndex] == nullptr)
      continue;
    modules[moduleIndex]->ensureExtras().layerTeleFlowData = m_moduleLayerTeleFlowData[moduleIndex];
  }
}

template class RegularizedMultilayerMapEquation<MemMapEquation, MemDeltaFlow>;
template class RegularizedMultilayerMapEquation<MapEquation<>, DeltaFlow>;

} // namespace infomap
