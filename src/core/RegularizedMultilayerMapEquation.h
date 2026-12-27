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
#include <ostream>
#include <vector>

namespace infomap {

/**
 * The map equation for state networks with teleportation within each layer.
 *
 * Physical nodes are coded as in MemMapEquation, which does all of that work. This
 * class only keeps the teleportation flow of each module in each layer, and adds what
 * it brings to the enter and exit flow of a move.
 */
class RegularizedMultilayerMapEquation final : private MemMapEquation {
  using Base = MemMapEquation;

public:
  using Base::DeltaFlowDataType;
  using Base::FlowDataType;

  // ===================================================
  // Getters
  // ===================================================

  using Base::getCodelength;
  using Base::getIndexCodelength;
  using Base::getModuleCodelength;

  // ===================================================
  // IO
  // ===================================================

  friend std::ostream& operator<<(std::ostream&, const RegularizedMultilayerMapEquation&);

  // ===================================================
  // Init
  // ===================================================

  using Base::init;
  using Base::initNetwork;
  using Base::initSubNetwork;
  using Base::initSuperNetwork;
  using Base::initTree;

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData);

  // The layer teleportation of the modules is only set up for nodes alone in their modules
  using StartsFromModules = std::false_type;

  // ===================================================
  // Codelength
  // ===================================================

  using Base::addMemoryContributions;
  using Base::calcCodelength;
  using Base::calcTreeCodelengthCost;
  using Base::getDeltaCodelengthOnMovingNode;
  using Base::getDeltaCodelengthOnMovingNodeHoisted;
  using Base::hoistOldSide;
  using Base::lowerBoundOfDeltaCodelength;
  using Base::lowerBoundsOfDeltaCodelength;
  using Base::prefetchMemoryContributions;

  bool boundsDeltaCodelength() const { return false; }

  void addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta);
  void addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, VectorMap<DeltaFlowDataType>& moduleDeltaFlow);

  // ===================================================
  // Consolidation
  // ===================================================

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    DeltaFlowDataType& oldModuleDelta,
                                    DeltaFlowDataType& newModuleDelta,
                                    std::vector<FlowDataType>& moduleFlowData,
                                    std::vector<unsigned int>& moduleMembers);

  void consolidateModules(std::vector<InfoNode*>& modules);

  // ===================================================
  // Debug
  // ===================================================

  using Base::printDebug;

  // ===================================================
  // Public member variables
  // ===================================================

  using Base::codelength;
  using Base::indexCodelength;
  using Base::moduleCodelength;

private:
  void initPartitionLayerTeleFlowData(std::vector<InfoNode*>& nodes);

  void addLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData);
  void removeLayerTeleFlow(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& layerTeleFlowData);

  using LayerTeleFlowMap = std::map<unsigned int, LayerTeleFlowData>;

  std::vector<LayerTeleFlowMap> m_moduleLayerTeleFlowData; // vector[moduleID] map<layerID, layer teleport flow>
};

} // namespace infomap

#endif // REGULARIZED_MULTILAYER_MAPEQUATION_H_
