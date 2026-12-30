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

/**
 * Add teleportation flow for predefined move
 */
template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, Delta& oldModuleDelta, Delta& newModuleDelta)
{
  BaseEquation::addTeleportationFlow(current, moduleFlowData, oldModuleDelta, newModuleDelta);

  auto& oldModuleLayerFlowData = m_moduleLayerTeleFlowData[oldModuleDelta.module];

  for (const auto& nodeLayerFlow : this->tree().extras(current).layerTeleFlowData) {
    auto itModuleLayer = oldModuleLayerFlowData.find(nodeLayerFlow.layerId);
    if (itModuleLayer != oldModuleLayerFlowData.end()) {
      const auto& moduleLayerFlow = itModuleLayer->second;
      oldModuleDelta.deltaEnter += (moduleLayerFlow.teleportFlow - nodeLayerFlow.teleportFlow) * nodeLayerFlow.teleportWeight;
      oldModuleDelta.deltaExit += nodeLayerFlow.teleportFlow * (moduleLayerFlow.teleportWeight - nodeLayerFlow.teleportWeight);
    }
  }

  auto& newModuleLayerFlowData = m_moduleLayerTeleFlowData[newModuleDelta.module];

  for (const auto& nodeLayerFlow : this->tree().extras(current).layerTeleFlowData) {
    auto itModuleLayer = newModuleLayerFlowData.find(nodeLayerFlow.layerId);
    if (itModuleLayer != newModuleLayerFlowData.end()) {
      const auto& moduleLayerFlow = itModuleLayer->second;
      newModuleDelta.deltaEnter += moduleLayerFlow.teleportFlow * nodeLayerFlow.teleportWeight;
      newModuleDelta.deltaExit += nodeLayerFlow.teleportFlow * moduleLayerFlow.teleportWeight;
    }
  }
}

template <typename BaseEquation, typename Delta>
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<Delta>& moduleDeltaFlow)
{
  BaseEquation::addTeleportationFlow(current, moduleFlowData, moduleDeltaFlow);

  for (const Delta& moduleDelta : moduleDeltaFlow) {
    const unsigned int moduleIndex = moduleDelta.module;
    double deltaEnter = 0;
    double deltaExit = 0;

    if (moduleIndex == current.index) {
      auto& oldModuleLayerFlowData = m_moduleLayerTeleFlowData[moduleIndex];

      // A single node here can be multiple nodes moving (coarse-tune), so need to check all layers
      for (const auto& nodeLayerFlow : this->tree().extras(current).layerTeleFlowData) {
        auto itModuleLayer = oldModuleLayerFlowData.find(nodeLayerFlow.layerId);
        if (itModuleLayer != oldModuleLayerFlowData.end()) {
          const auto& moduleLayerFlow = itModuleLayer->second;
          deltaEnter += (moduleLayerFlow.teleportFlow - nodeLayerFlow.teleportFlow) * nodeLayerFlow.teleportWeight;
          deltaExit += nodeLayerFlow.teleportFlow * (moduleLayerFlow.teleportWeight - nodeLayerFlow.teleportWeight);
        }
      }
    } else {
      auto& newModuleLayerFlowData = m_moduleLayerTeleFlowData[moduleIndex];

      for (const auto& nodeLayerFlow : this->tree().extras(current).layerTeleFlowData) {
        auto itModuleLayer = newModuleLayerFlowData.find(nodeLayerFlow.layerId);
        if (itModuleLayer != newModuleLayerFlowData.end()) {
          const auto& moduleLayerFlow = itModuleLayer->second;
          deltaEnter += moduleLayerFlow.teleportFlow * nodeLayerFlow.teleportWeight;
          deltaExit += nodeLayerFlow.teleportFlow * moduleLayerFlow.teleportWeight;
        }
      }
    }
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
void RegularizedMultilayerMapEquation<BaseEquation, Delta>::consolidateModules(std::vector<InfoNode*>& modules)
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
template class RegularizedMultilayerMapEquation<MapEquation<>, DeltaFlow>;

} // namespace infomap
