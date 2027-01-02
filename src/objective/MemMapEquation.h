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
#include "MapEquationBase.h"
#include "../core/FlowData.h"
#include "../utils/VectorMap.h"
#include "../utils/infomath.h"
#include <cstddef>
#include <vector>

namespace infomap {

struct Config;
class InfoNode;

// The map equation for state nodes, where the state nodes of a physical node that are in the
// same module share a codeword
class MemMapEquation : public MapEquation<MemDeltaFlow> {
  using Base = MapEquation<MemDeltaFlow>;

public:
  using DeltaFlowDataType = MemDeltaFlow;

  void init(const Config& config) override;

  void initNetwork(InfoNode& root) override;

  void initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  bool startsFromModules() const override { return true; }

  void initPartitionFromModules(const std::vector<InfoNode*>& nodes, const std::vector<ModuleFlowData>& moduleFlowData, unsigned int numModules) override;

  // The first physical nodes of a node: their list, the modules that hold them and those modules' data
  INFOMAP_ALWAYS_INLINE void prefetchMemoryContributions(const InfoNode& node, unsigned int step) const override
  {
    if (step == 0) {
      if (node.isModule())
        node.prefetchModule();
      else
        INFOMAP_PREFETCH(tree().leafData().physicalNodes().data() + node.number);
      return;
    }
    unsigned int count = 0;
    forEachPhysicalNode(node, [&](const PhysData& physData) {
      if (++count > 8)
        return;
      const auto& modules = m_physToModuleToMemNodes[physData.physNodeIndex];
      if (step == 1)
        INFOMAP_PREFETCH(&modules);
      else
        INFOMAP_PREFETCH(modules.data());
    });
  }

  void addMemoryContributions(InfoNode& current, MemDeltaFlow& oldModuleDelta, MemDeltaFlow& newModuleDelta) override;
  void addMemoryContributions(InfoNode& current, MemDeltaFlow& oldModuleDelta, VectorMap<MemDeltaFlow>& moduleDeltaFlow) override;

  double lowerBoundOfDeltaCodelength(const MemDeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const MemDeltaFlow& newModuleDelta, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers) const override
  {
    return Base::lowerBoundOfDeltaCodelength(oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers) - deltaOfPhysicalNodes(oldModuleDelta, newModuleDelta);
  }

  void lowerBoundsOfDeltaCodelength(const MemDeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const MemDeltaFlow* deltas, unsigned int count, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers, double* bounds) const override
  {
    Base::lowerBoundsOfDeltaCodelength(oldModuleDelta, oldSide, deltas, count, moduleFlowData, moduleMembers, bounds);
    for (unsigned int k = 0; k < count; ++k)
      bounds[k] -= deltaOfPhysicalNodes(oldModuleDelta, deltas[k]);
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

  void consolidateModules(const std::vector<InfoNode*>& modules) override;

private:
  // The change of nodeFlow_log_nodeFlow, which the codelength has with a minus sign. Both deltas have
  // got it from addMemoryContributions(), so a move costs no logarithm here.
  static double deltaOfPhysicalNodes(const MemDeltaFlow& oldModuleDelta, const MemDeltaFlow& newModuleDelta)
  {
    return oldModuleDelta.sumDeltaPlogpPhysFlow + newModuleDelta.sumDeltaPlogpPhysFlow + oldModuleDelta.sumPlogpPhysFlow - newModuleDelta.sumPlogpPhysFlow;
  }

  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const override;

  void initPhysicalNodes(InfoNode& root);
  void addPhysicalNodesOfRoot(InfoNode& root);
  void addPhysicalNodesOfLeafNodes();
  void renumberPhysicalNodes(InfoNode& root);
  void addPhysicalNodesOfModules(InfoNode& root);

  // Call use(PhysData) for the physical nodes of a module, with the flow of their state nodes there.
  // All flow of a leaf node is in one.
  template <typename Function>
  INFOMAP_ALWAYS_INLINE void forEachPhysicalNode(const InfoNode& node, Function&& use) const
  {
    if (!node.isModule()) {
      use(PhysData(tree().leafData().physicalNodes()[node.number], node.data.flow));
      return;
    }
    for (const PhysData& physicalNode : node.physicalNodes())
      use(physicalNode);
  }

  void initPartitionOfPhysicalNodes(const std::vector<InfoNode*>& nodes);

  void calculateNodeFlow_log_nodeFlow();

  void updatePhysicalNodes(InfoNode& current, unsigned int oldModuleIndex, unsigned int bestModuleIndex);

  using ModuleToMemNodes = std::vector<ModuleMemNodes>; // sorted by module id

  std::vector<ModuleToMemNodes> m_physToModuleToMemNodes; // vector[physicalNodeID] sorted vector of {moduleID, #memNodes, sumFlow}
  unsigned int m_numPhysicalNodes = 0;
  bool m_onlyLeafModulesHavePhysicalNodes = false;
};

} // namespace infomap

#endif // MEM_MAPEQUATION_H_
