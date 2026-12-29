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
#include "../core/FlowData.h"
#include <algorithm>
#include <cstddef>
#include <vector>

namespace infomap {

class InfoNode;

// The map equation for state nodes, where the state nodes of a physical node that are in the
// same module share a codeword
class MemMapEquation : public MapEquation<MemDeltaFlow> {
  using Base = MapEquation<MemDeltaFlow>;

public:
  using DeltaFlowDataType = MemDeltaFlow;

  void init(const Config& config) override;

  void initNetwork(InfoNode& root) override;

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  bool startsFromModules() const override { return true; }

  bool isPlainMapEquation() const override { return true; }

  void initPartitionFromModules(std::vector<InfoNode*>& nodes, const std::vector<ModuleFlowData>& moduleFlowData, unsigned int numModules) override;

  // The first physical nodes of a node: their list, the modules that hold them and those modules' data
  INFOMAP_ALWAYS_INLINE void prefetchMemoryContributions(const InfoNode& node, unsigned int step) const override
  {
    const auto* physicalNodes = node.objectiveData.physicalNodes.data();
    if (step == 0) {
      INFOMAP_PREFETCH(physicalNodes);
      return;
    }
    const auto count = std::min<std::size_t>(node.objectiveData.physicalNodes.size(), 8);
    for (std::size_t i = 0; i < count; ++i) {
      const auto& modules = m_physToModuleToMemNodes[physicalNodes[i].physNodeIndex];
      if (step == 1)
        INFOMAP_PREFETCH(&modules);
      else
        INFOMAP_PREFETCH(modules.data());
    }
  }

  void addMemoryContributions(InfoNode& current, MemDeltaFlow& oldModuleDelta, MemDeltaFlow& newModuleDelta) override;
  void addMemoryContributions(InfoNode& current, MemDeltaFlow& oldModuleDelta, VectorMap<MemDeltaFlow>& moduleDeltaFlow) override;

  double lowerBoundOfDeltaCodelength(const MemDeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const MemDeltaFlow& newModuleDelta, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers) const override
  {
    const double delta_nodeFlow_log_nodeFlow = oldModuleDelta.sumDeltaPlogpPhysFlow + newModuleDelta.sumDeltaPlogpPhysFlow + oldModuleDelta.sumPlogpPhysFlow - newModuleDelta.sumPlogpPhysFlow;
    return Base::lowerBoundOfDeltaCodelength(oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers) - delta_nodeFlow_log_nodeFlow;
  }

  void lowerBoundsOfDeltaCodelength(const MemDeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const MemDeltaFlow* deltas, unsigned int count, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers, double* bounds) const override
  {
    Base::lowerBoundsOfDeltaCodelength(oldModuleDelta, oldSide, deltas, count, moduleFlowData, moduleMembers, bounds);
    for (unsigned int k = 0; k < count; ++k) {
      const MemDeltaFlow& move = deltas[k];
      bounds[k] -= oldModuleDelta.sumDeltaPlogpPhysFlow + move.sumDeltaPlogpPhysFlow + oldModuleDelta.sumPlogpPhysFlow - move.sumPlogpPhysFlow;
    }
  }

  double getDeltaCodelengthOnMovingNode(InfoNode& current,
                                        MemDeltaFlow& oldModuleDelta,
                                        const OldSideTerms& oldSide,
                                        MemDeltaFlow& newModuleDelta,
                                        std::vector<ModuleFlowData>& moduleFlowData,
                                        std::vector<unsigned int>& moduleMembers) override;

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    MemDeltaFlow& oldModuleDelta,
                                    MemDeltaFlow& newModuleDelta,
                                    std::vector<ModuleFlowData>& moduleFlowData,
                                    std::vector<unsigned int>& moduleMembers) override;

  void consolidateModules(std::vector<InfoNode*>& modules) override;

private:
  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const override;

  void initPhysicalNodes(InfoNode& root);

  void initPartitionOfPhysicalNodes(std::vector<InfoNode*>& nodes);

  void calculateNodeFlow_log_nodeFlow();

  void updatePhysicalNodes(InfoNode& current, unsigned int oldModuleIndex, unsigned int bestModuleIndex);

  using ModuleToMemNodes = std::vector<ModuleMemNodes>; // sorted by module id

  std::vector<ModuleToMemNodes> m_physToModuleToMemNodes; // vector[physicalNodeID] sorted vector of {moduleID, #memNodes, sumFlow}
  unsigned int m_numPhysicalNodes = 0;
  bool m_onlyLeafModulesHavePhysicalNodes = false;
};

} // namespace infomap

#endif // MEM_MAPEQUATION_H_
