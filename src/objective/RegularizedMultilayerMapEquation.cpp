/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RegularizedMultilayerMapEquation.h"
#include "../core/InfoNode.h"

#include <stdexcept>

namespace infomap {

// ===================================================
// Init
// ===================================================

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  initPartitionLayerTeleFlowData(nodes);
  BaseEquation::initPartition(nodes, moduleFlowData);
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::initPartitionLayerTeleFlowData(const std::vector<InfoNode*>& nodes)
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
    moduleDeltaFlow.add(moduleIndex, Delta(moduleIndex, ExitFlow { deltaExit }, EnterFlow { deltaEnter }));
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
  auto& moduleLayerTeleFlowData = m_moduleLayerTeleFlowData[moduleIndex];
  for (const auto& layerData : layerTeleFlowData) {
    auto& moduleLayerData = moduleLayerTeleFlowData[layerData.layerId];
    moduleLayerData.layerId = layerData.layerId;
    moduleLayerData += layerData;
  }
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::removeLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData)
{
  auto& moduleLayerTeleFlowData = m_moduleLayerTeleFlowData[moduleIndex];
  for (const auto& layerData : layerTeleFlowData) {
    auto it = moduleLayerTeleFlowData.find(layerData.layerId);
    if (it == moduleLayerTeleFlowData.end())
      throw std::length_error("Couldn't find old module layer teleport data.");

    it->second -= layerData;
    if (it->second.isEmpty())
      moduleLayerTeleFlowData.erase(it);
  }
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::consolidateModules(const std::vector<InfoNode*>& modules)
{
  BaseEquation::consolidateModules(modules);

  for (unsigned int moduleIndex = 0; moduleIndex < modules.size(); ++moduleIndex) {
    if (modules[moduleIndex] == nullptr)
      continue;
    auto& moduleLayerTele = modules[moduleIndex]->ensureExtras().layerTeleFlowData;
    moduleLayerTele.clear();
    for (const auto& layerIt : m_moduleLayerTeleFlowData[moduleIndex]) {
      moduleLayerTele.push_back(layerIt.second);
    }
  }
}

template class RegularizedMultilayerMapEquation<MemMapEquation, MemDeltaFlow>;
template class RegularizedMultilayerMapEquation<BiasedMapEquation, DeltaFlow>;

} // namespace infomap
