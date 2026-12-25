/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef METADATA_ENCODING_MAPEQUATION_H_
#define METADATA_ENCODING_MAPEQUATION_H_

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "MapEquation.h"
#include "FlowData.h"
#include "MetaDataEncodingFlow.h"
#include "../utils/Log.h"

#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {

class InfoNode;

/**
 * The map equation on the coded flow of the metadata-dependent encoding of random walks.
 *
 * The flow between two nodes is the coded flow on their link plus the flow through the
 * groups that hold the receiving node (see MetaDataEncodingFlow). Both parts add up over
 * the nodes of a module, so a module keeps the sum of its nodes' groups, and moving a node
 * changes the enter and exit flow of two modules by its links and by products of its groups
 * with theirs.
 *
 * A step that is coded late can end far from where it started, so the modules that a node
 * gains from joining are not all among its link neighbours. Once modules have formed, the
 * modules that hold nodes of the cells the node sends most of that flow into are tried too.
 */
class MetaDataEncodingMapEquation final : private MapEquation<> {
  using Base = MapEquation<>;

public:
  using FlowDataType = ModuleFlowData;
  using DeltaFlowDataType = DeltaFlow;

  // ===================================================
  // Getters
  // ===================================================

  using Base::getIndexCodelength;

  using Base::getModuleCodelength;

  using Base::getCodelength;

  // ===================================================
  // IO
  // ===================================================

  using Base::print;
  friend std::ostream& operator<<(std::ostream& out, const MetaDataEncodingMapEquation& mapEq) { return mapEq.print(out); }

  // ===================================================
  // Init
  // ===================================================

  void init(const Config& config);

  void initTree(InfoNode& /*root*/) {}

  using Base::initNetwork;

  using Base::initSuperNetwork;

  using Base::initSubNetwork;

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData);

  // ===================================================
  // Codelength
  // ===================================================

  using Base::calcCodelength;

  // No partition-level term of its own; see MapEquation::calcTreeCodelengthCost.
  using Base::calcTreeCodelengthCost;

  using Base::addMemoryContributions;

  // Adds the modules reached through the cells the node sends its late-coded flow into
  void addMemoryContributions(InfoNode& current, DeltaFlow& oldModuleDelta, VectorMap<DeltaFlow>& moduleDeltaFlow);

  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, DeltaFlow& oldModuleDelta, DeltaFlow& newModuleDelta);
  void addTeleportationFlow(InfoNode& current, const std::vector<ModuleFlowData>& moduleFlowData, VectorMap<DeltaFlow>& moduleDeltaFlow);

  using Base::getDeltaCodelengthOnMovingNode;

  using Base::hoistOldSide;

  using Base::getDeltaCodelengthOnMovingNodeHoisted;

  // ===================================================
  // Consolidation
  // ===================================================

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    DeltaFlow& oldModuleDelta,
                                    DeltaFlow& newModuleDelta,
                                    std::vector<ModuleFlowData>& moduleFlowData,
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
  using Groups = std::vector<LayerTeleFlowData>; // sorted on group
  using ModuleCount = std::pair<unsigned int, unsigned int>; // module, number of nodes

  // Flow from the node into the module through the groups, and from the module into the node.
  // `nodeWeights` holds the groups of `nodeGroups` that the node has a share of.
  void groupFlowBetween(const Groups& nodeGroups, const Groups& nodeWeights, unsigned int moduleIndex, double& toModule, double& toNode) const;

  void addGroups(Groups& sum, const Groups& groups);
  void removeGroups(Groups& sum, const Groups& groups);

  void addToCell(unsigned int cell, unsigned int moduleIndex);
  void removeFromCell(unsigned int cell, unsigned int moduleIndex);

  // Cells the node is in, and cells it sends much of its late-coded flow into
  void candidateCells(const InfoNode& current, std::vector<unsigned int>& cells) const;

  std::shared_ptr<const MetaDataEncodingFlow> m_flow;
  // The flow that leaves a node for a module runs through the groups that hold nodes of the
  // module, a handful, and the flow back through the groups that hold the node. Keeping the
  // former apart prices a move by those few groups and not by all the groups of the node.
  std::vector<Groups> m_moduleGroups; // vector[module]: summed flow of every group of its nodes
  std::vector<Groups> m_moduleWeights; // vector[module]: summed weight of the groups that hold its nodes
  Groups m_nodeWeights; // of the node being moved
  Groups m_merged;
  std::unordered_map<unsigned int, std::vector<ModuleCount>> m_cellModules; // cell -> modules with nodes in it
  // The first pass over single nodes forms modules from links alone. With every node a module
  // of its own, a cell names as many modules as it has nodes, and none of them is worth more
  // than a link neighbour.
  bool m_tryCellModules = false;
};

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING

#endif // METADATA_ENCODING_MAPEQUATION_H_
