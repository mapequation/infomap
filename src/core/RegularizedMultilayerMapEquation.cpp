/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RegularizedMultilayerMapEquation.h"
#include "InfoNode.h"

#include <stdexcept>

namespace infomap {

// ===================================================
// IO
// ===================================================

std::ostream& operator<<(std::ostream& out, const RegularizedMultilayerMapEquation& mapEq)
{
  return mapEq.print(out);
}

// ===================================================
// Init
// ===================================================

void RegularizedMultilayerMapEquation::initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  initPartitionLayerTeleFlowData(nodes);
  Base::initPartition(nodes, moduleFlowData);
}

void RegularizedMultilayerMapEquation::initPartitionLayerTeleFlowData(std::vector<InfoNode*>& nodes)
{
  m_moduleLayerTeleFlowData.clear();
  m_moduleLayerTeleFlowData.resize(nodes.size());

  for (auto& n : nodes) {
    InfoNode& node = *n;
    addLayerTeleFlow(node.index, node.layerTeleFlowData());
  }
}

// ===================================================
// Codelength
// ===================================================

/**
 * Add teleportation flow for predefined move
 */
void RegularizedMultilayerMapEquation::addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta)
{
  // TODO: Optimize: check if teleportFlow is zero and skip this (true for multilayer regularization now)
  Base::addTeleportationFlow(current, moduleFlowData, oldModuleDelta, newModuleDelta);

  auto& oldModuleLayerFlowData = m_moduleLayerTeleFlowData[oldModuleDelta.module];

  for (const auto& nodeLayerFlow : current.layerTeleFlowData()) {
    auto itModuleLayer = oldModuleLayerFlowData.find(nodeLayerFlow.layerId);
    if (itModuleLayer != oldModuleLayerFlowData.end()) {
      const auto& moduleLayerFlow = itModuleLayer->second;
      oldModuleDelta.deltaEnter += (moduleLayerFlow.teleportFlow - nodeLayerFlow.teleportFlow) * nodeLayerFlow.teleportWeight;
      oldModuleDelta.deltaExit += nodeLayerFlow.teleportFlow * (moduleLayerFlow.teleportWeight - nodeLayerFlow.teleportWeight);
    }
  }

  auto& newModuleLayerFlowData = m_moduleLayerTeleFlowData[newModuleDelta.module];

  for (const auto& nodeLayerFlow : current.layerTeleFlowData()) {
    auto itModuleLayer = newModuleLayerFlowData.find(nodeLayerFlow.layerId);
    if (itModuleLayer != newModuleLayerFlowData.end()) {
      const auto& moduleLayerFlow = itModuleLayer->second;
      newModuleDelta.deltaEnter += moduleLayerFlow.teleportFlow * nodeLayerFlow.teleportWeight;
      newModuleDelta.deltaExit += nodeLayerFlow.teleportFlow * moduleLayerFlow.teleportWeight;
    }
  }
}

void RegularizedMultilayerMapEquation::addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, VectorMap<DeltaFlowDataType>& moduleDeltaFlow)
{
  Base::addTeleportationFlow(current, moduleFlowData, moduleDeltaFlow);

  const auto* moduleDeltaEnterExit = moduleDeltaFlow.values();

  for (unsigned int j = 0; j < moduleDeltaFlow.size(); ++j) {
    const auto& deltaEnterExit = moduleDeltaEnterExit[j];
    auto moduleIndex = deltaEnterExit.module;
    double deltaEnter = 0;
    double deltaExit = 0;

    if (moduleIndex == current.index) {
      auto& oldModuleLayerFlowData = m_moduleLayerTeleFlowData[moduleIndex];

      // A single node here can be multiple nodes moving (coarse-tune), so need to check all layers
      for (const auto& nodeLayerFlow : current.layerTeleFlowData()) {
        auto itModuleLayer = oldModuleLayerFlowData.find(nodeLayerFlow.layerId);
        if (itModuleLayer != oldModuleLayerFlowData.end()) {
          const auto& moduleLayerFlow = itModuleLayer->second;
          deltaEnter += (moduleLayerFlow.teleportFlow - nodeLayerFlow.teleportFlow) * nodeLayerFlow.teleportWeight;
          deltaExit += nodeLayerFlow.teleportFlow * (moduleLayerFlow.teleportWeight - nodeLayerFlow.teleportWeight);
        }
      }
    } else {
      auto& newModuleLayerFlowData = m_moduleLayerTeleFlowData[moduleIndex];

      for (const auto& nodeLayerFlow : current.layerTeleFlowData()) {
        auto itModuleLayer = newModuleLayerFlowData.find(nodeLayerFlow.layerId);
        if (itModuleLayer != newModuleLayerFlowData.end()) {
          const auto& moduleLayerFlow = itModuleLayer->second;
          deltaEnter += moduleLayerFlow.teleportFlow * nodeLayerFlow.teleportWeight;
          deltaExit += nodeLayerFlow.teleportFlow * moduleLayerFlow.teleportWeight;
        }
      }
    }
    moduleDeltaFlow.add(moduleIndex, DeltaFlowDataType(moduleIndex, deltaExit, deltaEnter));
  }
}

// ===================================================
// Consolidation
// ===================================================

void RegularizedMultilayerMapEquation::updateCodelengthOnMovingNode(InfoNode& current,
                                                                    DeltaFlowDataType& oldModuleDelta,
                                                                    DeltaFlowDataType& newModuleDelta,
                                                                    std::vector<FlowDataType>& moduleFlowData,
                                                                    std::vector<unsigned int>& moduleMembers)
{
  Base::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  removeLayerTeleFlow(oldModuleDelta.module, current.layerTeleFlowData());
  addLayerTeleFlow(newModuleDelta.module, current.layerTeleFlowData());
}

void RegularizedMultilayerMapEquation::addLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData)
{
  auto& moduleLayerTeleFlowData = m_moduleLayerTeleFlowData[moduleIndex];
  for (const auto& layerData : layerTeleFlowData) {
    auto& moduleLayerData = moduleLayerTeleFlowData[layerData.layerId];
    moduleLayerData.layerId = layerData.layerId;
    moduleLayerData += layerData;
  }
}

void RegularizedMultilayerMapEquation::removeLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData)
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

void RegularizedMultilayerMapEquation::consolidateModules(std::vector<InfoNode*>& modules)
{
  Base::consolidateModules(modules);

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

} // namespace infomap
