/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "MetaDataEncodingMapEquation.h"
#include "InfoNode.h"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  // How many of the cells that receive most late-coded flow from a node name candidate modules
  const unsigned int numTopCells = 3;

  // A module being moved also tries the cells that receive at least this share of that flow
  const double minCellShare = 0.01;

  const LayerTeleFlowData* findGroup(const std::vector<LayerTeleFlowData>& groups, unsigned int group)
  {
    const auto it = std::lower_bound(groups.begin(), groups.end(), group, [](const LayerTeleFlowData& data, unsigned int target) { return data.layerId < target; });
    return it != groups.end() && it->layerId == group ? &*it : nullptr;
  }

} // namespace

// ===================================================
// Init
// ===================================================

void MetaDataEncodingMapEquation::init(const Config& config)
{
  Log(3) << "MetaDataEncodingMapEquation::init()...\n";
  Base::init(config);
  m_flow = config.metaDataEncodingFlow;
}

void MetaDataEncodingMapEquation::initPartition(std::vector<InfoNode*>& nodes)
{
  m_moduleGroups.clear();
  m_moduleGroups.resize(nodes.size());
  m_cellModules.clear();
  m_tryCellModules = !nodes.empty() && !nodes.front()->isLeaf();

  const unsigned int numCells = m_flow ? m_flow->numCells : 0;
  for (InfoNode* n : nodes) {
    const InfoNode& node = *n;
    addGroups(node.index, node.layerTeleFlowData());
    for (const auto& group : node.layerTeleFlowData()) {
      if (group.layerId < numCells && group.teleportWeight > 0.0)
        addToCell(group.layerId, node.index);
    }
  }

  Base::calculateCodelength(nodes);
}

// ===================================================
// Codelength
// ===================================================

void MetaDataEncodingMapEquation::groupFlowBetween(const std::vector<LayerTeleFlowData>& nodeGroups, const GroupMap& moduleGroups, double& toModule, double& toNode) const
{
  toModule = 0.0;
  toNode = 0.0;
  if (moduleGroups.empty())
    return;
  for (const auto& nodeGroup : nodeGroups) {
    const auto it = moduleGroups.find(nodeGroup.layerId);
    if (it != moduleGroups.end()) {
      toModule += nodeGroup.teleportFlow * it->second.teleportWeight;
      toNode += it->second.teleportFlow * nodeGroup.teleportWeight;
    }
  }
}

void MetaDataEncodingMapEquation::candidateCells(const InfoNode& current, std::vector<unsigned int>& cells) const
{
  cells.clear();
  if (!m_flow)
    return;
  const auto& flow = *m_flow;
  const auto& groups = current.layerTeleFlowData();

  // Flow into a cell: its own record plus its share of the spread of every group above it
  double totalFlow = 0.0;
  std::vector<std::pair<double, unsigned int>> received;
  for (const auto& group : groups) {
    totalFlow += group.teleportFlow;
    if (group.layerId >= flow.numCells)
      continue;
    if (group.teleportWeight > 0.0) {
      cells.push_back(group.layerId);
      continue;
    }
    double cellFlow = group.teleportFlow;
    for (unsigned int g = group.layerId; !flow.isCoarsest(g);) {
      g = flow.groupParent[g];
      const auto* above = findGroup(groups, g);
      if (above != nullptr)
        cellFlow += above->teleportFlow * flow.groupVisitRate[group.layerId] / flow.groupVisitRate[g];
    }
    received.emplace_back(cellFlow, group.layerId);
  }

  const std::size_t numTop = std::min<std::size_t>(numTopCells, received.size());
  std::partial_sort(received.begin(), received.begin() + numTop, received.end(), [](const std::pair<double, unsigned int>& a, const std::pair<double, unsigned int>& b) { return a.first > b.first; });
  const double minFlow = current.isLeaf() ? 0.0 : minCellShare * totalFlow;
  for (std::size_t i = 0; i < received.size(); ++i) {
    if (i < numTop || (minFlow > 0.0 && received[i].first >= minFlow))
      cells.push_back(received[i].second);
  }
}

void MetaDataEncodingMapEquation::addMemoryContributions(InfoNode& current, DeltaFlow& /*oldModuleDelta*/, VectorMap<DeltaFlow>& moduleDeltaFlow)
{
  if (!m_tryCellModules)
    return;
  std::vector<unsigned int> cells;
  candidateCells(current, cells);
  for (unsigned int cell : cells) {
    const auto it = m_cellModules.find(cell);
    if (it == m_cellModules.end())
      continue;
    for (const auto& moduleCount : it->second)
      moduleDeltaFlow.add(moduleCount.first, DeltaFlow(moduleCount.first, 0.0, 0.0));
  }
}

void MetaDataEncodingMapEquation::addTeleportationFlow(InfoNode& current, const std::vector<FlowData>& moduleFlowData, DeltaFlow& oldModuleDelta, DeltaFlow& newModuleDelta)
{
  Base::addTeleportationFlow(current, moduleFlowData, oldModuleDelta, newModuleDelta);

  // Nodes are being placed in given modules, so the search that follows starts from modules
  m_tryCellModules = true;

  const auto& nodeGroups = current.layerTeleFlowData();
  double toModule = 0.0;
  double toNode = 0.0;
  double toSelf = 0.0;
  for (const auto& nodeGroup : nodeGroups)
    toSelf += nodeGroup.teleportFlow * nodeGroup.teleportWeight;

  groupFlowBetween(nodeGroups, m_moduleGroups[oldModuleDelta.module], toModule, toNode);
  oldModuleDelta.deltaExit += toModule - toSelf;
  oldModuleDelta.deltaEnter += toNode - toSelf;

  groupFlowBetween(nodeGroups, m_moduleGroups[newModuleDelta.module], toModule, toNode);
  newModuleDelta.deltaExit += toModule;
  newModuleDelta.deltaEnter += toNode;
}

void MetaDataEncodingMapEquation::addTeleportationFlow(InfoNode& current, const std::vector<FlowData>& moduleFlowData, VectorMap<DeltaFlow>& moduleDeltaFlow)
{
  Base::addTeleportationFlow(current, moduleFlowData, moduleDeltaFlow);

  const auto& nodeGroups = current.layerTeleFlowData();
  if (nodeGroups.empty())
    return;
  double toSelf = 0.0;
  for (const auto& nodeGroup : nodeGroups)
    toSelf += nodeGroup.teleportFlow * nodeGroup.teleportWeight;

  const auto& moduleDeltas = moduleDeltaFlow.values();
  const unsigned int numModules = moduleDeltaFlow.size();
  for (unsigned int j = 0; j < numModules; ++j) {
    const unsigned int moduleIndex = moduleDeltas[j].module;
    double toModule = 0.0;
    double toNode = 0.0;
    groupFlowBetween(nodeGroups, m_moduleGroups[moduleIndex], toModule, toNode);
    // The node's own module holds the node: take out what the node sends to itself
    if (moduleIndex == current.index) {
      toModule -= toSelf;
      toNode -= toSelf;
    }
    moduleDeltaFlow.add(moduleIndex, DeltaFlow(moduleIndex, toModule, toNode));
  }
}

// ===================================================
// Consolidation
// ===================================================

void MetaDataEncodingMapEquation::updateCodelengthOnMovingNode(InfoNode& current,
                                                               DeltaFlow& oldModuleDelta,
                                                               DeltaFlow& newModuleDelta,
                                                               std::vector<FlowData>& moduleFlowData,
                                                               std::vector<unsigned int>& moduleMembers)
{
  Base::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  const auto& nodeGroups = current.layerTeleFlowData();
  removeGroups(oldModuleDelta.module, nodeGroups);
  addGroups(newModuleDelta.module, nodeGroups);

  const unsigned int numCells = m_flow ? m_flow->numCells : 0;
  for (const auto& group : nodeGroups) {
    if (group.layerId < numCells && group.teleportWeight > 0.0) {
      removeFromCell(group.layerId, oldModuleDelta.module);
      addToCell(group.layerId, newModuleDelta.module);
    }
  }
}

void MetaDataEncodingMapEquation::addGroups(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& groups)
{
  auto& moduleGroups = m_moduleGroups[moduleIndex];
  for (const auto& group : groups) {
    auto& moduleGroup = moduleGroups[group.layerId];
    moduleGroup.layerId = group.layerId;
    moduleGroup += group;
  }
}

void MetaDataEncodingMapEquation::removeGroups(unsigned int moduleIndex, const std::vector<LayerTeleFlowData>& groups)
{
  auto& moduleGroups = m_moduleGroups[moduleIndex];
  for (const auto& group : groups) {
    const auto it = moduleGroups.find(group.layerId);
    if (it == moduleGroups.end())
      throw std::length_error("Couldn't find the groups of a node in its module.");

    it->second -= group;
    // Erased, not left at zero: what is left of the sums is rounding
    if (it->second.isEmpty())
      moduleGroups.erase(it);
  }
}

void MetaDataEncodingMapEquation::addToCell(unsigned int cell, unsigned int moduleIndex)
{
  auto& modules = m_cellModules[cell];
  for (auto& moduleCount : modules) {
    if (moduleCount.first == moduleIndex) {
      ++moduleCount.second;
      return;
    }
  }
  modules.emplace_back(moduleIndex, 1);
}

void MetaDataEncodingMapEquation::removeFromCell(unsigned int cell, unsigned int moduleIndex)
{
  auto& modules = m_cellModules[cell];
  for (auto& moduleCount : modules) {
    if (moduleCount.first == moduleIndex) {
      if (--moduleCount.second == 0) {
        moduleCount = modules.back();
        modules.pop_back();
      }
      return;
    }
  }
}

void MetaDataEncodingMapEquation::consolidateModules(std::vector<InfoNode*>& modules)
{
  for (unsigned int moduleIndex = 0; moduleIndex < modules.size(); ++moduleIndex) {
    if (modules[moduleIndex] == nullptr)
      continue;
    auto& groups = modules[moduleIndex]->ensureExtras().layerTeleFlowData;
    groups.clear();
    groups.reserve(m_moduleGroups[moduleIndex].size());
    for (const auto& it : m_moduleGroups[moduleIndex])
      groups.push_back(it.second);
  }
}

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
