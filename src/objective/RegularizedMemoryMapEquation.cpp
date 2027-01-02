/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RegularizedMemoryMapEquation.h"
#include "../core/InfoNode.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

namespace infomap {

namespace {
  bool isBefore(const MemoryTeleportation::Part& a, const MemoryTeleportation::Part& b) { return a.physicalNode < b.physicalNode; }
} // namespace

// ===================================================
// Init
// ===================================================

template <typename BaseEquation, typename Delta>
void RegularizedMemoryMapEquation<BaseEquation, Delta>::initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  m_teleportation = this->tree().leafData().memoryTeleportation().get();
  if (m_teleportation != nullptr) {
    m_modules.clear();
    m_modules.resize(nodes.size());
    m_nodeParts.clear();
    m_nodeStart.assign(1, 0);
    Parts parts;
    for (const InfoNode* node : nodes) {
      parts.clear();
      this->tree().addTeleportParts(*node, parts);
      MemoryTeleportation::sumParts(parts);
      m_nodeParts.insert(m_nodeParts.end(), parts.begin(), parts.end());
      m_nodeStart.push_back(static_cast<unsigned int>(m_nodeParts.size()));
    }
    for (const InfoNode* node : nodes)
      addTo(node->index, partsOf(*node));
  }
  BaseEquation::initPartition(nodes, moduleFlowData);
}

// ===================================================
// Codelength
// ===================================================

template <typename BaseEquation, typename Delta>
INFOMAP_ALWAYS_INLINE inline void RegularizedMemoryMapEquation<BaseEquation, Delta>::addTeleportation(const MemoryTeleportVisit& visit, unsigned int currentModule, Delta& delta) const
{
  const Module& module = m_modules[delta.module];
  const bool isInModule = delta.module == currentModule;
  if (module.numNodes == (isInModule ? 1u : 0u))
    return; // There is no other node
  auto flow = visit.flowBetween({ module.parts.data(), module.parts.data() + module.parts.size() }, module.flow, module.weight);
  if (isInModule) {
    const auto within = visit.flowWithin();
    flow.enter -= within.enter;
    flow.exit -= within.exit;
  }
  delta.deltaEnter += flow.enter;
  delta.deltaExit += flow.exit;
}

template <typename BaseEquation, typename Delta>
void RegularizedMemoryMapEquation<BaseEquation, Delta>::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, Delta& oldModuleDelta, Delta& newModuleDelta)
{
  BaseEquation::addTeleportationFlow(current, moduleFlowData, oldModuleDelta, newModuleDelta);
  if (m_teleportation == nullptr)
    return;

  const MemoryTeleportVisit visit(*m_teleportation, partsOf(current));
  addTeleportation(visit, current.index, oldModuleDelta);
  addTeleportation(visit, current.index, newModuleDelta);
}

template <typename BaseEquation, typename Delta>
void RegularizedMemoryMapEquation<BaseEquation, Delta>::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<Delta>& moduleDeltaFlow)
{
  BaseEquation::addTeleportationFlow(current, moduleFlowData, moduleDeltaFlow);
  if (m_teleportation == nullptr)
    return;

  for (const Delta& delta : moduleDeltaFlow)
    INFOMAP_PREFETCH(&m_modules[delta.module]);
  const MemoryTeleportVisit visit(*m_teleportation, partsOf(current));
  for (const Delta& delta : moduleDeltaFlow)
    INFOMAP_PREFETCH(m_modules[delta.module].parts.data());
  for (Delta& delta : moduleDeltaFlow)
    addTeleportation(visit, current.index, delta);
}

// ===================================================
// Consolidation
// ===================================================

template <typename BaseEquation, typename Delta>
void RegularizedMemoryMapEquation<BaseEquation, Delta>::updateCodelengthOnMovingNode(InfoNode& current,
                                                                                     Delta& oldModuleDelta,
                                                                                     Delta& newModuleDelta,
                                                                                     std::vector<ModuleFlowData>& moduleFlowData,
                                                                                     std::vector<unsigned int>& moduleMembers)
{
  BaseEquation::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);
  if (m_teleportation == nullptr)
    return;

  removeFrom(oldModuleDelta.module, partsOf(current));
  addTo(newModuleDelta.module, partsOf(current));
}

template <typename BaseEquation, typename Delta>
void RegularizedMemoryMapEquation<BaseEquation, Delta>::addTo(unsigned int moduleIndex, PartRange parts)
{
  Module& module = m_modules[moduleIndex];
  ++module.numNodes;
  for (const Part& part : parts) {
    module.flow += part.flow;
    module.weight += part.weight;
  }
  if (module.parts.empty()) {
    module.parts.assign(parts.begin(), parts.end());
    return;
  }
  const auto numParts = static_cast<std::ptrdiff_t>(module.parts.size());
  auto position = module.parts.begin();
  for (const Part& part : parts) {
    const auto end = module.parts.begin() + numParts;
    position = std::lower_bound(position, end, part, isBefore);
    if (position != end && position->physicalNode == part.physicalNode) {
      *position += part;
      continue;
    }
    // The parts that the module lacks are put last, and then in order
    const auto index = position - module.parts.begin();
    module.parts.push_back(part);
    position = module.parts.begin() + index;
  }
  std::inplace_merge(module.parts.begin(), module.parts.begin() + numParts, module.parts.end(), isBefore);
}

template <typename BaseEquation, typename Delta>
void RegularizedMemoryMapEquation<BaseEquation, Delta>::removeFrom(unsigned int moduleIndex, PartRange parts)
{
  Module& module = m_modules[moduleIndex];
  if (module.numNodes == 1) {
    module = Module(); // Without what the rounding would leave
    return;
  }
  --module.numNodes;
  auto position = module.parts.begin();
  for (const Part& part : parts) {
    module.flow -= part.flow;
    module.weight -= part.weight;
    position = std::lower_bound(position, module.parts.end(), part, isBefore);
    if (position == module.parts.end() || position->physicalNode != part.physicalNode)
      throw std::length_error("Couldn't find the teleportation of a node in its module.");
    *position -= part;
  }
  module.parts.erase(std::remove_if(module.parts.begin(), module.parts.end(), [](const Part& part) { return part.count == 0; }), module.parts.end());
}

template <typename BaseEquation, typename Delta>
void RegularizedMemoryMapEquation<BaseEquation, Delta>::consolidateModules(const std::vector<InfoNode*>& modules)
{
  BaseEquation::consolidateModules(modules);

  for (std::size_t i = 0; i < m_modules.size(); ++i) {
    if (modules[i] == nullptr)
      continue;
    Parts& parts = modules[i]->ensureExtras().teleportParts;
    parts = std::move(m_modules[i].parts);
    parts.shrink_to_fit();
  }
  // The next partition starts from the modules in the tree
  m_modules = std::vector<Module>();
  m_nodeParts = Parts();
  m_nodeStart = std::vector<unsigned int>();
}

template class RegularizedMemoryMapEquation<MemMapEquation, MemDeltaFlow>;
template class RegularizedMemoryMapEquation<MapEquation<>, DeltaFlow>;

} // namespace infomap
