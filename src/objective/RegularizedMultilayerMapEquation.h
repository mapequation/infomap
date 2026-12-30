/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef REGULARIZED_MULTILAYER_MAPEQUATION_H_
#define REGULARIZED_MULTILAYER_MAPEQUATION_H_

#include "MapEquation.h"
#include "MemMapEquation.h"

#include <map>
#include <vector>

namespace infomap {

/**
 * A map equation with teleportation within each layer of a multilayer network.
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

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  // The layer teleportation of the modules is only set up for nodes alone in their modules
  bool startsFromModules() const override { return false; }

  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, Delta& oldModuleDelta, Delta& newModuleDelta) override;
  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<Delta>& moduleDeltaFlow) override;

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    Delta& oldModuleDelta,
                                    Delta& newModuleDelta,
                                    std::vector<ModuleFlowData>& moduleFlowData,
                                    std::vector<unsigned int>& moduleMembers) override;

  void consolidateModules(std::vector<InfoNode*>& modules) override;

private:
  void initPartitionLayerTeleFlowData(std::vector<InfoNode*>& nodes);

  void addLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData);
  void removeLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData);

  using LayerTeleFlowMap = std::map<unsigned int, LayerTeleFlowData>;

  std::vector<LayerTeleFlowMap> m_moduleLayerTeleFlowData; // vector[moduleID] map<layerID, layer teleport flow>
};

// For state nodes, where those of a physical node that are in the same module share a codeword
using RegularizedMultilayerMemMapEquation = RegularizedMultilayerMapEquation<MemMapEquation, MemDeltaFlow>;

// For modules, which have a codeword each
using RegularizedMultilayerSuperMapEquation = RegularizedMultilayerMapEquation<MapEquation<>, DeltaFlow>;

extern template class RegularizedMultilayerMapEquation<MemMapEquation, MemDeltaFlow>;
extern template class RegularizedMultilayerMapEquation<MapEquation<>, DeltaFlow>;

} // namespace infomap

#endif // REGULARIZED_MULTILAYER_MAPEQUATION_H_
