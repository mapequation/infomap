/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef REGULARIZED_MEMORY_MAPEQUATION_H_
#define REGULARIZED_MEMORY_MAPEQUATION_H_

#include "MapEquation.h"
#include "MemMapEquation.h"
#include "../network/MemoryTeleportation.h"

#include <vector>

namespace infomap {

/**
 * A map equation for the regularized flow of a memory network, which teleports by what the state nodes
 * remember.
 *
 * What the codewords are is up to BaseEquation. This class keeps the parts of each module in that
 * teleportation (MemoryTeleportation::Part), and adds what it brings to the enter and exit flow of a move.
 */
template <typename BaseEquation, typename Delta>
class RegularizedMemoryMapEquation final : public BaseEquation {
public:
  using DeltaFlowDataType = Delta;

  void initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  // The parts of the modules are only set up for nodes alone in their modules
  bool startsFromModules() const override { return false; }

  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, Delta& oldModuleDelta, Delta& newModuleDelta) override;
  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<Delta>& moduleDeltaFlow) override;

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    Delta& oldModuleDelta,
                                    Delta& newModuleDelta,
                                    std::vector<ModuleFlowData>& moduleFlowData,
                                    std::vector<unsigned int>& moduleMembers) override;

  void consolidateModules(const std::vector<InfoNode*>& modules) override;

private:
  using Part = MemoryTeleportation::Part;
  using Parts = MemoryTeleportation::Parts;
  using PartRange = Range<const Part*>;

  struct Module {
    double flow = 0.0; // The sums over the parts
    double weight = 0.0;
    unsigned int numNodes = 0;
    Parts parts;
  };

  PartRange partsOf(const InfoNode& node) const { return rowOf(m_nodeParts, m_nodeStart, node.number); }

  // Add what the node would teleport to and from the module, which can be the one that it is in
  void addTeleportation(const MemoryTeleportVisit& visit, unsigned int currentModule, Delta& delta) const;

  void addTo(unsigned int moduleIndex, PartRange parts);
  void removeFrom(unsigned int moduleIndex, PartRange parts);

  const MemoryTeleportation* m_teleportation = nullptr; // Null if nothing teleports
  Parts m_nodeParts; // Those of each node, by its number
  std::vector<unsigned int> m_nodeStart;
  std::vector<Module> m_modules;
};

// For state nodes, where those of a physical node that are in the same module share a codeword
using RegularizedMemoryMemMapEquation = RegularizedMemoryMapEquation<MemMapEquation, MemDeltaFlow>;

// For modules, which have a codeword each
using RegularizedMemorySuperMapEquation = RegularizedMemoryMapEquation<MapEquation<>, DeltaFlow>;

extern template class RegularizedMemoryMapEquation<MemMapEquation, MemDeltaFlow>;
extern template class RegularizedMemoryMapEquation<MapEquation<>, DeltaFlow>;

} // namespace infomap

#endif // REGULARIZED_MEMORY_MAPEQUATION_H_
