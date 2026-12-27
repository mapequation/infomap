/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef META_MAPEQUATION_H_
#define META_MAPEQUATION_H_

#include "MapEquation.h"
#include "FlowData.h"
#include "../utils/Log.h"
#include "../utils/MetaCollection.h"
#include <vector>
#include <utility>

namespace infomap {

class InfoNode;

class MetaMapEquation final : private MapEquation<> {
  using Base = MapEquation<>;

public:
  using FlowDataType = ModuleFlowData;
  using DeltaFlowDataType = DeltaFlow;

  // ===================================================
  // Getters
  // ===================================================

  using Base::getIndexCodelength;

  double getModuleCodelength() const;

  double getCodelength() const;

  double getMetaCodelength(bool unweighted = false) const
  {
    return unweighted ? metaCodelength : metaDataRate * metaCodelength;
  };

  // ===================================================
  // IO
  // ===================================================

  std::ostream& print(std::ostream& out) const;
  friend std::ostream& operator<<(std::ostream&, const MetaMapEquation&);

  // ===================================================
  // Init
  // ===================================================

  void init(const Config& config);

  void initTree(InfoNode& root);

  void initNetwork(InfoNode& root);

  using Base::initSuperNetwork;

  using Base::initSubNetwork;

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData);

  using StartsFromModules = std::false_type;

  // ===================================================
  // Codelength
  // ===================================================

  double calcCodelength(const InfoNode& parent) const;

  // No partition-level term of its own; see MapEquation::calcTreeCodelengthCost.
  using Base::calcTreeCodelengthCost;

  using Base::addMemoryContributions;

  using Base::prefetchMemoryContributions;

  using Base::addTeleportationFlow;

  using Base::countsTeleportation;

  double getDeltaCodelengthOnMovingNode(InfoNode& current,
                                        DeltaFlow& oldModuleDelta,
                                        DeltaFlow& newModuleDelta,
                                        std::vector<ModuleFlowData>& moduleFlowData,
                                        std::vector<unsigned int>& moduleMembers);

  OldSideTerms hoistOldSide(InfoNode& current,
                            DeltaFlow& oldModuleDelta,
                            std::vector<FlowDataType>& moduleFlowData);

  bool boundsDeltaCodelength() const { return false; }

  using Base::lowerBoundOfDeltaCodelength;
  using Base::lowerBoundsOfDeltaCodelength;

  double getDeltaCodelengthOnMovingNodeHoisted(InfoNode& current,
                                               DeltaFlow& oldModuleDelta,
                                               const OldSideTerms& oldSide,
                                               DeltaFlow& newModuleDelta,
                                               std::vector<ModuleFlowData>& moduleFlowData,
                                               std::vector<unsigned int>& moduleMembers);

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

  void printDebug() const;

private:
  // ===================================================
  // Private member functions
  // ===================================================
  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const;

  // ===================================================
  // Init
  // ===================================================

  void initMetaNodes(InfoNode& root);

  void initPartitionOfMetaNodes(std::vector<InfoNode*>& nodes);

  // ===================================================
  // Codelength
  // ===================================================

  void calculateCodelength(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData);

  using Base::calculateCodelengthTerms;

  using Base::calculateCodelengthFromCodelengthTerms;

  // ===================================================
  // Consolidation
  // ===================================================

  void updateMetaData(InfoNode& current, unsigned int oldModuleIndex, unsigned int bestModuleIndex);

public:
  // ===================================================
  // Public member variables
  // ===================================================

  using Base::codelength;
  using Base::indexCodelength;
  using Base::moduleCodelength;

private:
  // ===================================================
  // Private member functions
  // ===================================================

  // The meta codelength of a module as if the node were added (sign > 0) or removed (sign < 0)
  double calcModuleCodelengthWith(unsigned int module, const InfoNode& node, int sign) const;

  double calcDeltaMetaCodelength(const InfoNode& current, unsigned int oldModule, double oldModuleCodelengthWithoutNode, unsigned int newModule) const;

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

  // For meta data
  struct ModuleMeta {
    MetaCollection collection;
    double codelength = 0.0; // of the collection, which only changes when a node moves
  };

  std::vector<ModuleMeta> m_moduleMeta; // by module index

  // The old module's codelength without the node that hoistOldSide() was called for
  double m_oldModuleCodelengthWithoutNode = 0.0;

  unsigned int numMetaDataDimensions = 0;
  double metaDataRate = 1.0;
  bool weightByFlow = true;
  double metaCodelength = 0.0;
  double m_unweightedNodeFlow = 0.0;
};

} // namespace infomap

#endif // META_MAPEQUATION_H_
