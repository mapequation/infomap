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
#include "MapEquationBase.h"
#include "../core/FlowData.h"
#include "../core/MetaCollection.h"
#include <ostream>
#include <vector>

namespace infomap {

class StateNetwork;
struct Config;
class InfoNode;

// The map equation with a codebook of metadata for each module
class MetaMapEquation final : public MapEquation<> {
  using Base = MapEquation<>;

public:
  using DeltaFlowDataType = DeltaFlow;

  double getModuleCodelength() const override;

  double getCodelength() const override;

  double getMetaEntropy() const override { return metaCodelength; }

  double getMetaCodelength() const override { return metaDataRate * metaCodelength; }

  double sampleSize() const override { return m_numNodesOfNetwork; }

  void setSampleSize(double size) override
  {
    m_numNodesOfNetwork = size;
    m_isPartOfNetwork = true;
  }

  void print(std::ostream& out) const override;

  void checkSupported(const Config& config) const override;

  void init(const Config& config) override;

  void initLeafNodes(InfoNode& root, const StateNetwork& network, const NetworkFlow& flow) override;

  void initTree(InfoNode& root) override;

  void initNetwork(InfoNode& root) override;

  void initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  OldSideTerms hoistOldSide(InfoNode& current,
                            DeltaFlow& oldModuleDelta,
                            std::vector<ModuleFlowData>& moduleFlowData) override;

  // At a high rate, rounding the metadata term takes more than the margin of the bound
  bool boundsDeltaCodelength() const override { return metaDataRate <= 1; }

  double getDeltaCodelengthOnMovingNode(InfoNode& current,
                                        DeltaFlow& oldModuleDelta,
                                        const OldSideTerms& oldSide,
                                        DeltaFlow& newModuleDelta,
                                        std::vector<ModuleFlowData>& moduleFlowData,
                                        std::vector<unsigned int>& moduleMembers) override;

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    DeltaFlow& oldModuleDelta,
                                    DeltaFlow& newModuleDelta,
                                    std::vector<ModuleFlowData>& moduleFlowData,
                                    std::vector<unsigned int>& moduleMembers) override;

  void consolidateModules(const std::vector<InfoNode*>& modules) override;

private:
  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const override;

  // Null for a node that has none yet
  const MetaCollection* metaCollectionOf(const InfoNode& node) const noexcept;
  MetaCollection& ensureMetaCollection(InfoNode& node);

  // Add the meta data of the node, on its first dimension, or of the nodes in it
  void addMetaDataOf(const InfoNode& node, MetaCollection& collection) const;

  void initMetaNodes(InfoNode& root);

  void initPartitionOfMetaNodes(const std::vector<InfoNode*>& nodes);

  void updateMetaData(InfoNode& current, unsigned int oldModuleIndex, unsigned int bestModuleIndex);

  // The meta codelength of a module as if the node were added (sign > 0) or removed (sign < 0)
  double calcModuleCodelengthWith(unsigned int module, const InfoNode& node, int sign) const;

  double calcDeltaMetaCodelength(const InfoNode& current, unsigned int oldModule, double oldModuleCodelengthWithoutNode, unsigned int newModule) const;

  struct ModuleMeta {
    MetaCollection collection;
    double codelength = 0.0; // of the collection, which only changes when a node moves
  };

  std::vector<ModuleMeta> m_moduleMeta; // by module index

  unsigned int m_numDimensions = 0;
  double metaDataRate = 1.0;
  bool weightByFlow = true;
  double metaCodelength = 0.0;
  double m_numNodesOfNetwork = 0.0;
  bool m_isPartOfNetwork = false; // In a sub-search, which is given the number
};

} // namespace infomap

#endif // META_MAPEQUATION_H_
