/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef REGULARIZED_MULTILAYER_MAPEQUATION_H_
#define REGULARIZED_MULTILAYER_MAPEQUATION_H_

#include "MemMapEquation.h"

#include <map>
#include <vector>

namespace infomap {

/**
 * The map equation for state networks with teleportation within each layer.
 *
 * Physical nodes are coded as in MemMapEquation. This class keeps the teleportation flow of
 * each module in each layer, and adds what it brings to the enter and exit flow of a move.
 */
class RegularizedMultilayerMapEquation final : public MemMapEquation {
  using Base = MemMapEquation;

public:
  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  // The layer teleportation of the modules is only set up for nodes alone in their modules
  bool startsFromModules() const override { return false; }

  // Where a node teleports to depends on the other nodes of its module in the same layer
  bool isPlainMapEquation() const override { return false; }

  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, MemDeltaFlow& oldModuleDelta, MemDeltaFlow& newModuleDelta) override;
  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<MemDeltaFlow>& moduleDeltaFlow) override;

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    MemDeltaFlow& oldModuleDelta,
                                    MemDeltaFlow& newModuleDelta,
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

} // namespace infomap

#endif // REGULARIZED_MULTILAYER_MAPEQUATION_H_
