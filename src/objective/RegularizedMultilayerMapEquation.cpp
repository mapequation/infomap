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

namespace {

  /**
   * The teleportation of a node by layer, zero in the layers that the node is not in.
   *
   * A state of a memory network can be in hundreds of layers, and to find each of them in every
   * module that it may move to is most of the search. With this the layers of the module are read in
   * order instead. It lasts as long as the visit to the node, and a thread has one at a time.
   */
  class TeleportationByLayer {
  public:
    explicit TeleportationByLayer(const std::vector<LayerTeleFlowData>& layers) : m_layers(layers), m_byLayer(storage())
    {
      if (!m_layers.empty() && m_byLayer.size() <= m_layers.back().layerId)
        m_byLayer.resize(m_layers.back().layerId + 1);
      for (const auto& layer : m_layers)
        m_byLayer[layer.layerId] = layer;
    }

    ~TeleportationByLayer()
    {
      for (const auto& layer : m_layers)
        m_byLayer[layer.layerId] = TeleportFlow();
    }

    TeleportationByLayer(const TeleportationByLayer&) = delete;
    TeleportationByLayer& operator=(const TeleportationByLayer&) = delete;
    TeleportationByLayer(TeleportationByLayer&&) = delete;
    TeleportationByLayer& operator=(TeleportationByLayer&&) = delete;

    // As addTeleportationWithinLayers(), and the sums are the same to the last bit
    template <bool IsOld>
    void addTo(const std::vector<LayerTeleFlowData>& moduleLayers, double& deltaEnter, double& deltaExit) const
    {
      const std::size_t numLayers = m_byLayer.size();
      for (const LayerTeleFlowData& module : moduleLayers) {
        if (module.layerId >= numLayers)
          return;
        const TeleportFlow& node = m_byLayer[module.layerId];
        deltaEnter += (IsOld ? module.teleportFlow - node.teleportFlow : module.teleportFlow) * node.teleportWeight;
        deltaExit += node.teleportFlow * (IsOld ? module.teleportWeight - node.teleportWeight : module.teleportWeight);
      }
    }

  private:
    // Kept between the nodes, as all layers would else be cleared for each
    static std::vector<TeleportFlow>& storage()
    {
      static thread_local std::vector<TeleportFlow> byLayer;
      return byLayer;
    }

    const std::vector<LayerTeleFlowData>& m_layers;
    std::vector<TeleportFlow>& m_byLayer;
  };

  // To search for a layer in a long list takes about as long as to read this many
  constexpr std::size_t kLayersPerSearch = 8;

} // namespace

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

  const Layers& nodeLayers = this->tree().extras(current).layerTeleFlowData;
  // The leaf nodes of a multilayer network are in one layer, which is found at once
  if (nodeLayers.size() <= 4) {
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
    return;
  }

  const TeleportationByLayer node(nodeLayers);
  for (const Delta& moduleDelta : moduleDeltaFlow) {
    const unsigned int moduleIndex = moduleDelta.module;
    const Layers& moduleLayers = m_moduleLayerTeleFlowData[moduleIndex];
    const bool isFewer = moduleLayers.size() < kLayersPerSearch * nodeLayers.size();
    double deltaEnter = 0;
    double deltaExit = 0;
    if (moduleIndex == current.index) {
      if (isFewer)
        node.addTo<true>(moduleLayers, deltaEnter, deltaExit);
      else
        addTeleportationWithinLayers<true>(current, moduleIndex, deltaEnter, deltaExit);
    } else {
      if (isFewer)
        node.addTo<false>(moduleLayers, deltaEnter, deltaExit);
      else
        addTeleportationWithinLayers<false>(current, moduleIndex, deltaEnter, deltaExit);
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
