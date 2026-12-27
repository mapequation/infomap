/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MEM_MAPEQUATION_H_
#define MEM_MAPEQUATION_H_

#include "MapEquation.h"
#include "FlowData.h"
#include "../utils/Log.h"
#include <vector>
#include <set>
#include <map>
#include <utility>

namespace infomap {

class InfoNode;

class MemMapEquation final : private MapEquation<ModuleFlowData, MemDeltaFlow> {
  using Base = MapEquation<ModuleFlowData, MemDeltaFlow>;

public:
  using FlowDataType = ModuleFlowData;
  using DeltaFlowDataType = MemDeltaFlow;

  // ===================================================
  // Getters
  // ===================================================

  using Base::getIndexCodelength;

  using Base::getModuleCodelength;

  using Base::getCodelength;

  // ===================================================
  // IO
  // ===================================================

  std::ostream& print(std::ostream& out) const;
  friend std::ostream& operator<<(std::ostream&, const MemMapEquation&);

  // ===================================================
  // Init
  // ===================================================

  void init(const Config& config);

  void initTree(InfoNode& /*root*/) {}

  void initNetwork(InfoNode& root);

  void initSuperNetwork(InfoNode& root);

  void initSubNetwork(InfoNode& root);

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData);

  using StartsFromModules = std::true_type;
  void initPartition(std::vector<InfoNode*>& nodes, const std::vector<ModuleFlowData>& moduleFlowData, unsigned int numModules);

  // ===================================================
  // Codelength
  // ===================================================

  double calcCodelength(const InfoNode& parent) const;

  // No partition-level term of its own; see MapEquation::calcTreeCodelengthCost.
  using Base::calcTreeCodelengthCost;

  // The first physical nodes of a node: their list, the modules that hold them and those modules' data
  INFOMAP_ALWAYS_INLINE void prefetchMemoryContributions(const InfoNode& node, unsigned int step) const
  {
    const auto* physicalNodes = node.physicalNodes.begin();
    if (step == 0) {
      INFOMAP_PREFETCH(physicalNodes);
      return;
    }
    const unsigned int count = std::min(node.physicalNodes.size(), 8u);
    for (unsigned int i = 0; i < count; ++i) {
      const auto& modules = m_physToModuleToMemNodes[physicalNodes[i].physNodeIndex];
      if (step == 1)
        INFOMAP_PREFETCH(&modules);
      else
        INFOMAP_PREFETCH(modules.data());
    }
  }

  void addMemoryContributions(InfoNode& current, DeltaFlowDataType& oldModuleDelta, VectorMap<DeltaFlowDataType>& moduleDeltaFlow);

  using Base::addTeleportationFlow;

  using Base::countsTeleportation;

  double getDeltaCodelengthOnMovingNode(InfoNode& current,
                                        DeltaFlowDataType& oldModuleDelta,
                                        DeltaFlowDataType& newModuleDelta,
                                        std::vector<FlowDataType>& moduleFlowData,
                                        std::vector<unsigned int>& moduleMembers);

  using Base::hoistOldSide;

  using Base::boundsDeltaCodelength;

  double lowerBoundOfDeltaCodelength(const DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlowDataType& newModuleDelta, const std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>& moduleMembers) const
  {
    const double delta_nodeFlow_log_nodeFlow = oldModuleDelta.sumDeltaPlogpPhysFlow + newModuleDelta.sumDeltaPlogpPhysFlow + oldModuleDelta.sumPlogpPhysFlow - newModuleDelta.sumPlogpPhysFlow;
    return Base::lowerBoundOfDeltaCodelength(oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers) - delta_nodeFlow_log_nodeFlow;
  }

  void lowerBoundsOfDeltaCodelength(const DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlowDataType* deltas, const unsigned int* order, unsigned int count, const std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>& moduleMembers, double* bounds) const
  {
    Base::lowerBoundsOfDeltaCodelength(oldModuleDelta, oldSide, deltas, order, count, moduleFlowData, moduleMembers, bounds);
    for (unsigned int k = 0; k < count; ++k) {
      const DeltaFlowDataType& move = deltas[order[k]];
      bounds[k] -= oldModuleDelta.sumDeltaPlogpPhysFlow + move.sumDeltaPlogpPhysFlow + oldModuleDelta.sumPlogpPhysFlow - move.sumPlogpPhysFlow;
    }
  }

  double getDeltaCodelengthOnMovingNodeHoisted(InfoNode& current,
                                               DeltaFlowDataType& oldModuleDelta,
                                               const OldSideTerms& oldSide,
                                               DeltaFlowDataType& newModuleDelta,
                                               std::vector<FlowDataType>& moduleFlowData,
                                               std::vector<unsigned int>& moduleMembers);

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

  void printDebug() const;

private:
  // ===================================================
  // Private member functions
  // ===================================================
  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const;

  // ===================================================
  // Init
  // ===================================================

  void initPhysicalNodes(InfoNode& root);

  void initPartitionOfPhysicalNodes(std::vector<InfoNode*>& nodes);

  // ===================================================
  // Codelength
  // ===================================================

  void calculateCodelength(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData);

  using Base::calculateCodelengthTerms;

  using Base::calculateCodelengthFromCodelengthTerms;

  void calculateNodeFlow_log_nodeFlow();

  // ===================================================
  // Consolidation
  // ===================================================

  void updatePhysicalNodes(InfoNode& current, unsigned int oldModuleIndex, unsigned int bestModuleIndex);

  void addMemoryContributionsAndUpdatePhysicalNodes(InfoNode& current, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta);

public:
  // ===================================================
  // Public member variables
  // ===================================================

  using Base::codelength;
  using Base::indexCodelength;
  using Base::moduleCodelength;

private:
  // ===================================================
  // Private member variables
  // ===================================================

  using Base::enter_log_enter;
  using Base::enterFlow;
  using Base::enterFlow_log_enterFlow;
  using Base::exit_log_exit;
  using Base::flow_log_flow; // node.(flow + exitFlow)
  using Base::nodeFlow_log_nodeFlow; // constant while the leaf network is the same

  // For hierarchical
  using Base::exitNetworkFlow;
  using Base::exitNetworkFlow_log_exitNetworkFlow;

  using ModuleToMemNodes = std::vector<ModuleMemNodes>; // sorted by module id

  std::vector<ModuleToMemNodes> m_physToModuleToMemNodes; // vector[physicalNodeID] sorted vector of {moduleID, #memNodes, sumFlow}
  unsigned int m_numPhysicalNodes = 0;
  bool m_memoryContributionsAdded = false;
};

} // namespace infomap

#endif // MEM_MAPEQUATION_H_
