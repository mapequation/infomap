/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "MetaDataEncodingMapEquation.h"
#include "../core/InfoNode.h"
#include "../utils/InfomapError.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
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

  // The groups that the node has a share of: the ones that hold it, or hold nodes of it
  void weightedGroups(const std::vector<LayerTeleFlowData>& groups, std::vector<LayerTeleFlowData>& weighted)
  {
    weighted.clear();
    for (const auto& group : groups) {
      if (group.teleportWeight > 0.0)
        weighted.push_back(group);
    }
  }

} // namespace

// ===================================================
// Init
// ===================================================

void MetaDataEncodingMapEquation::checkSupported(const Config& config) const
{
  // Decided from the input, which is not read when the flags are checked
  if (config.haveMemory() || config.isMultilayerNetwork())
    throw InfomapError(ExitCode::InvalidArguments, "--meta-data-encoding does not support memory or multilayer input");
  if (!config.isUndirectedClustering())
    throw InfomapError(ExitCode::InvalidArguments, "--meta-data-encoding requires undirected flow");
}

void MetaDataEncodingMapEquation::initLeafNodes(InfoNode& root, const StateNetwork& /*network*/)
{
  const MetaDataEncodingFlow& flow = *m_flow;
  unsigned int nodeIndex = 0;
  for (InfoNode& node : root) {
    auto& groups = node.ensureExtras().layerTeleFlowData;
    groups.reserve(flow.groupOffsets[nodeIndex + 1] - flow.groupOffsets[nodeIndex]);
    for (unsigned int k = flow.groupOffsets[nodeIndex]; k < flow.groupOffsets[nodeIndex + 1]; ++k)
      groups.emplace_back(flow.groupData[k].group, flow.groupData[k].flow, flow.groupData[k].weight);
    ++nodeIndex;
  }
}

void MetaDataEncodingMapEquation::initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  m_moduleGroups.clear();
  m_moduleGroups.resize(nodes.size());
  m_moduleWeights.clear();
  m_moduleWeights.resize(nodes.size());
  m_cellModules.clear();
  m_tryCellModules = !nodes.empty() && !nodes.front()->isLeaf();

  const unsigned int numCells = m_flow ? m_flow->numCells : 0;
  for (InfoNode* n : nodes) {
    const InfoNode& node = *n;
    m_moduleGroups[node.index] = node.layerTeleFlowData();
    weightedGroups(node.layerTeleFlowData(), m_moduleWeights[node.index]);
    for (const auto& group : m_moduleWeights[node.index]) {
      if (group.layerId < numCells)
        addToCell(group.layerId, node.index);
    }
  }

  Base::initPartition(nodes, moduleFlowData);
}

// ===================================================
// Codelength
// ===================================================

double MetaDataEncodingMapEquation::codelength(const MetaDataEncodingFlow& flow, const std::vector<unsigned int>& modules)
{
  const unsigned int numNodes = flow.numNodes;
  if (modules.size() != numNodes)
    throw std::invalid_argument("The partition must hold a module for every node.");
  unsigned int numModules = 0;
  for (unsigned int module : modules)
    numModules = std::max(numModules, module + 1);

  std::vector<double> moduleFlow(numModules, 0.0), enter(numModules, 0.0), exit(numModules, 0.0);
  double nodeFlowLogNodeFlow = 0.0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    moduleFlow[modules[i]] += flow.codedFlow[i];
    nodeFlowLogNodeFlow += infomath::plogp(flow.codedFlow[i]);
    for (unsigned int e = flow.linkOffsets[i]; e < flow.linkOffsets[i + 1]; ++e) {
      const unsigned int j = flow.linkTargets[e];
      if (modules[j] != modules[i]) {
        exit[modules[i]] += flow.linkFlows[e];
        enter[modules[j]] += flow.linkFlows[e];
      }
    }
  }

  // Sum the groups of each module in turn, then take what leaves and enters it through them
  std::vector<unsigned int> firstNode(numModules + 1, 0);
  for (unsigned int module : modules)
    ++firstNode[module + 1];
  for (unsigned int m = 0; m < numModules; ++m)
    firstNode[m + 1] += firstNode[m];
  std::vector<unsigned int> nodesByModule(numNodes);
  {
    std::vector<unsigned int> next(firstNode.begin(), firstNode.end() - 1);
    for (unsigned int i = 0; i < numNodes; ++i)
      nodesByModule[next[modules[i]]++] = i;
  }
  std::vector<MetaDataEncodingFlow::GroupFlow> sum(flow.numGroups());
  std::vector<char> inModule(flow.numGroups(), 0);
  std::vector<unsigned int> groupsInModule;
  for (unsigned int m = 0; m < numModules; ++m) {
    groupsInModule.clear();
    for (unsigned int n = firstNode[m]; n < firstNode[m + 1]; ++n) {
      const unsigned int i = nodesByModule[n];
      for (unsigned int k = flow.groupOffsets[i]; k < flow.groupOffsets[i + 1]; ++k) {
        const unsigned int group = flow.groupData[k].group;
        if (!inModule[group]) {
          inModule[group] = 1;
          groupsInModule.push_back(group);
        }
        sum[group].flow += flow.groupData[k].flow;
        sum[group].weight += flow.groupData[k].weight;
      }
    }
    for (unsigned int group : groupsInModule) {
      const auto& total = flow.groupTotal[group];
      exit[m] += sum[group].flow * (total.weight - sum[group].weight);
      enter[m] += (total.flow - sum[group].flow) * sum[group].weight;
      sum[group] = {};
      inModule[group] = 0;
    }
  }

  double sumEnter = 0.0;
  double enterLogEnter = 0.0;
  double exitLogExit = 0.0;
  double flowLogFlow = 0.0;
  for (unsigned int m = 0; m < numModules; ++m) {
    sumEnter += enter[m];
    enterLogEnter += infomath::plogp(enter[m]);
    exitLogExit += infomath::plogp(exit[m]);
    flowLogFlow += infomath::plogp(exit[m] + moduleFlow[m]);
  }
  return infomath::plogp(sumEnter) - enterLogEnter - exitLogExit + flowLogFlow - nodeFlowLogNodeFlow;
}

void MetaDataEncodingMapEquation::groupFlowBetween(const Groups& nodeGroups, const Groups& nodeWeights, unsigned int moduleIndex, double& toModule, double& toNode) const
{
  toModule = 0.0;
  toNode = 0.0;
  for (const auto& moduleWeight : m_moduleWeights[moduleIndex]) {
    const auto* nodeGroup = findGroup(nodeGroups, moduleWeight.layerId);
    if (nodeGroup != nullptr)
      toModule += nodeGroup->teleportFlow * moduleWeight.teleportWeight;
  }
  const auto& moduleGroups = m_moduleGroups[moduleIndex];
  for (const auto& nodeWeight : nodeWeights) {
    const auto* moduleGroup = findGroup(moduleGroups, nodeWeight.layerId);
    if (moduleGroup != nullptr)
      toNode += moduleGroup->teleportFlow * nodeWeight.teleportWeight;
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
  std::partial_sort(received.begin(), std::next(received.begin(), static_cast<std::ptrdiff_t>(numTop)), received.end(), [](const std::pair<double, unsigned int>& a, const std::pair<double, unsigned int>& b) { return a.first > b.first; });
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

void MetaDataEncodingMapEquation::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, DeltaFlow& oldModuleDelta, DeltaFlow& newModuleDelta)
{
  Base::addTeleportationFlow(current, moduleFlowData, oldModuleDelta, newModuleDelta);

  // Nodes are being placed in given modules, so the search that follows starts from modules
  m_tryCellModules = true;

  const auto& nodeGroups = current.layerTeleFlowData();
  weightedGroups(nodeGroups, m_nodeWeights);
  double toModule = 0.0;
  double toNode = 0.0;
  double toSelf = 0.0;
  for (const auto& nodeWeight : m_nodeWeights)
    toSelf += nodeWeight.teleportFlow * nodeWeight.teleportWeight;

  groupFlowBetween(nodeGroups, m_nodeWeights, oldModuleDelta.module, toModule, toNode);
  oldModuleDelta.deltaExit += toModule - toSelf;
  oldModuleDelta.deltaEnter += toNode - toSelf;

  groupFlowBetween(nodeGroups, m_nodeWeights, newModuleDelta.module, toModule, toNode);
  newModuleDelta.deltaExit += toModule;
  newModuleDelta.deltaEnter += toNode;
}

void MetaDataEncodingMapEquation::addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<DeltaFlow>& moduleDeltaFlow)
{
  Base::addTeleportationFlow(current, moduleFlowData, moduleDeltaFlow);

  const auto& nodeGroups = current.layerTeleFlowData();
  if (nodeGroups.empty())
    return;
  weightedGroups(nodeGroups, m_nodeWeights);
  double toSelf = 0.0;
  for (const auto& nodeWeight : m_nodeWeights)
    toSelf += nodeWeight.teleportFlow * nodeWeight.teleportWeight;

  const auto& moduleDeltas = moduleDeltaFlow.values();
  const unsigned int numModules = moduleDeltaFlow.size();
  for (unsigned int j = 0; j < numModules; ++j) {
    const unsigned int moduleIndex = moduleDeltas[j].module;
    double toModule = 0.0;
    double toNode = 0.0;
    groupFlowBetween(nodeGroups, m_nodeWeights, moduleIndex, toModule, toNode);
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
                                                               std::vector<ModuleFlowData>& moduleFlowData,
                                                               std::vector<unsigned int>& moduleMembers)
{
  Base::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  const auto& nodeGroups = current.layerTeleFlowData();
  weightedGroups(nodeGroups, m_nodeWeights);
  removeGroups(m_moduleGroups[oldModuleDelta.module], nodeGroups);
  addGroups(m_moduleGroups[newModuleDelta.module], nodeGroups);
  removeGroups(m_moduleWeights[oldModuleDelta.module], m_nodeWeights);
  addGroups(m_moduleWeights[newModuleDelta.module], m_nodeWeights);

  const unsigned int numCells = m_flow ? m_flow->numCells : 0;
  for (const auto& group : m_nodeWeights) {
    if (group.layerId < numCells) {
      removeFromCell(group.layerId, oldModuleDelta.module);
      addToCell(group.layerId, newModuleDelta.module);
    }
  }
}

void MetaDataEncodingMapEquation::addGroups(Groups& sum, const Groups& groups)
{
  m_merged.clear();
  m_merged.reserve(sum.size() + groups.size());
  auto own = sum.begin();
  for (const auto& group : groups) {
    for (; own != sum.end() && own->layerId < group.layerId; ++own)
      m_merged.push_back(*own);
    m_merged.push_back(group);
    if (own != sum.end() && own->layerId == group.layerId) {
      m_merged.back() += *own;
      ++own;
    }
  }
  m_merged.insert(m_merged.end(), own, sum.end());
  sum.swap(m_merged);
}

void MetaDataEncodingMapEquation::removeGroups(Groups& sum, const Groups& groups)
{
  auto kept = sum.begin();
  auto own = sum.begin();
  for (const auto& group : groups) {
    for (; own != sum.end() && own->layerId < group.layerId; ++own, ++kept)
      *kept = *own;
    if (own == sum.end() || own->layerId != group.layerId)
      throw std::length_error("Couldn't find the groups of a node in its module.");
    *own -= group;
    // Dropped, not left at zero: what is left of the sums is rounding
    if (!own->isEmpty()) {
      *kept = *own;
      ++kept;
    }
    ++own;
  }
  for (; own != sum.end(); ++own, ++kept)
    *kept = *own;
  sum.erase(kept, sum.end());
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
    groups = m_moduleGroups[moduleIndex];
    // The weight is the share of the group's nodes that the module holds. Summed apart from
    // the flows, it is zero and not rounding where the module holds none of them.
    auto weight = m_moduleWeights[moduleIndex].begin();
    const auto lastWeight = m_moduleWeights[moduleIndex].end();
    for (auto& group : groups) {
      for (; weight != lastWeight && weight->layerId < group.layerId; ++weight) {}
      group.teleportWeight = weight != lastWeight && weight->layerId == group.layerId ? weight->teleportWeight : 0.0;
    }
  }
}

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
