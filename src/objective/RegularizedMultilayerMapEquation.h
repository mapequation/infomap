/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef REGULARIZED_MULTILAYER_MAPEQUATION_H_
#define REGULARIZED_MULTILAYER_MAPEQUATION_H_

#include "BiasedMapEquation.h"
#include "MapEquationBase.h"
#include "MemMapEquation.h"
#include "../core/FlowData.h"
#include "../utils/VectorMap.h"

#include <map>
#include <vector>

namespace infomap {

/**
 * A map equation with teleportation within each layer of a multilayer network, or to the other side
 * of a bipartite one, where the sides take the place of layers (NetworkFlow::forEachTeleportLayer()).
 *
 * What the codewords are is up to BaseEquation. This class keeps the teleportation flow of each module in
 * each layer, and adds what it brings to the enter and exit flow of a move.
 *
 * The parameter is not called Base, since MSVC then takes it for the private Base of that class.
 */
template <typename BaseEquation, typename Delta>
class RegularizedMultilayerMapEquation final : public BaseEquation {
public:
  using DeltaFlowDataType = Delta;

  void initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  // The layer teleportation of the modules is only set up for nodes alone in their modules
  bool startsFromModules() const override { return false; }

  bool supportsParallelMoves() const override { return false; }

  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, Delta& oldModuleDelta, Delta& newModuleDelta) override;
  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<Delta>& moduleDeltaFlow) override;

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    Delta& oldModuleDelta,
                                    Delta& newModuleDelta,
                                    std::vector<ModuleFlowData>& moduleFlowData,
                                    std::vector<unsigned int>& moduleMembers) override;

  void consolidateModules(const std::vector<InfoNode*>& modules) override;

private:
  void initPartitionLayerTeleFlowData(const std::vector<InfoNode*>& nodes);

  // Add what the teleportation within layers between a node and a module brings to a delta. The old
  // module is counted without the node. It is a template to choose that outside the loop: inside, it
  // makes the whole run about 2 % slower.
  template <bool IsOld>
  void addTeleportationWithinLayers(const InfoNode& current, unsigned int moduleIndex, double& deltaEnter, double& deltaExit) const
  {
    const LayerTeleFlowMap& moduleLayers = m_moduleLayerTeleFlowData[moduleIndex];
    // The node has several layers if it is a module, as in coarse-tuning
    for (const LayerTeleFlowData& node : this->tree().extras(current).layerTeleFlowData) {
      const auto moduleLayer = moduleLayers.find(node.layerId);
      if (moduleLayer == moduleLayers.end())
        continue;
      const TeleportFlow& module = moduleLayer->second;
      deltaEnter += (IsOld ? module.teleportFlow - node.teleportFlow : module.teleportFlow) * node.teleportWeight;
      deltaExit += node.teleportFlow * (IsOld ? module.teleportWeight - node.teleportWeight : module.teleportWeight);
    }
  }

  void addLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData);
  void removeLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData);

  using LayerTeleFlowMap = std::map<unsigned int, LayerTeleFlowData>;

  std::vector<LayerTeleFlowMap> m_moduleLayerTeleFlowData; // vector[moduleID] map<layerID, layer teleport flow>
};

// For state nodes, where those of a physical node that are in the same module share a codeword
using RegularizedMultilayerMemMapEquation = RegularizedMultilayerMapEquation<MemMapEquation, MemDeltaFlow>;

// For modules, and for the nodes of a bipartite network, which have a codeword each
using RegularizedMultilayerNodeMapEquation = RegularizedMultilayerMapEquation<BiasedMapEquation, DeltaFlow>;

extern template class RegularizedMultilayerMapEquation<MemMapEquation, MemDeltaFlow>;
extern template class RegularizedMultilayerMapEquation<BiasedMapEquation, DeltaFlow>;

} // namespace infomap

#endif // REGULARIZED_MULTILAYER_MAPEQUATION_H_
