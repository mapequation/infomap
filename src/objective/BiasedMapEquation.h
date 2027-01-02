/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef BIASED_MAPEQUATION_H_
#define BIASED_MAPEQUATION_H_

#include "MapEquation.h"
#include "MapEquationBase.h"
#include "../core/FlowData.h"
#include <ostream>
#include <vector>

namespace infomap {

struct Config;
class InfoNode;
class StateNetwork;

// The map equation with a cost for missing a preferred number of modules, and a correction
// for the entropy bias of a small sample. Both are off by default, which leaves the plain one.
class BiasedMapEquation : public MapEquation<> {
  using Base = MapEquation<>;

public:
  using DeltaFlowDataType = DeltaFlow;

  double getIndexCodelength() const override;

  double getModuleCodelength() const override;

  double getCodelength() const override;

  double getEntropyBiasCorrection() const;

  void print(std::ostream& out) const override;

  void init(const Config& config) override;

  void initSubNetwork(InfoNode& root) override;

  void initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  bool startsFromModules() const override { return true; }

  void initPartitionFromModules(const std::vector<InfoNode*>& nodes, const std::vector<ModuleFlowData>& moduleFlowData, unsigned int numModules) override;

  // The |K - K_pref| cost, charged once from the tree's own top-module count.
  double calcTreeCodelengthCost(unsigned int numTopModules) const override;

  // The cost of missing the preferred number of modules, or an entropy correction scaled up,
  // can be so large that rounding the sum with it takes more than the margin of the bound
  bool boundsDeltaCodelength() const override { return m_parameters.preferredNumModules == 0 && (!m_parameters.useEntropyBiasCorrection || m_parameters.entropyBiasCorrectionMultiplier <= 1); }

  double lowerBoundOfDeltaCodelength(const DeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlow& newModuleDelta, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers) const override
  {
    const double bound = Base::lowerBoundOfDeltaCodelength(oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers);
    return m_parameters.useEntropyBiasCorrection ? bound + calcDeltaEntropyBiasCorrection(getDeltaNumModulesIfMoving(oldModuleDelta.module, newModuleDelta.module, moduleMembers)) : bound;
  }

  void lowerBoundsOfDeltaCodelength(const DeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlow* deltas, unsigned int count, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers, double* bounds) const override
  {
    Base::lowerBoundsOfDeltaCodelength(oldModuleDelta, oldSide, deltas, count, moduleFlowData, moduleMembers, bounds);
    if (m_parameters.useEntropyBiasCorrection) {
      for (unsigned int k = 0; k < count; ++k)
        bounds[k] += calcDeltaEntropyBiasCorrection(getDeltaNumModulesIfMoving(oldModuleDelta.module, deltas[k].module, moduleMembers));
    }
  }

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

  bool hasParameters() const override { return true; }

  ObjectiveParameters parameters() const override { return m_parameters; }

  void setParameters(const ObjectiveParameters& parameters) override { m_parameters = parameters; }

  double sampleSize() const override { return m_totalDegree; }

  void setSampleSize(double size) override { m_totalDegree = size; }

  void setNetworkProperties(const StateNetwork& network) override;

  // A module codebook has a free parameter per node it holds, so the modules of a sub- or
  // super-network hold only its own nodes. With the count of the whole network, such a search
  // charged every partition it tracked for all its nodes, but not the one-level codelength it is
  // compared with, which is priced on the tree. So it fell back to one module too often.
  void setNumNodes(unsigned int numNodes) override { m_numNodes = numNodes; }

  bool supportsParallelMoves() const override { return true; }

private:
  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const override;
  double calcCodelengthOnModuleOfModules(const InfoNode& parent) const override;

  static int getDeltaNumModulesIfMoving(unsigned int oldModule, unsigned int newModule, std::vector<unsigned int>& moduleMembers);

  void setNumModules(unsigned int numModules);

  bool hasExitCodeword(const InfoNode& module) const;
  double calcCodebookFreeParameters(const InfoNode& parent) const;

  double calcNumModuleCost(unsigned int numModules) const;

  unsigned int numModulesAfterMove(int deltaNumModules) const;

  double bitsPerFreeParameter() const;
  double calcIndexEntropyBiasCorrection(unsigned int numModules) const;
  double calcModuleEntropyBiasCorrection(unsigned int numModules) const;
  double calcEntropyBiasCorrection(unsigned int numModules) const;
  double calcDeltaEntropyBiasCorrection(int deltaNumModules) const;

  ObjectiveParameters m_parameters;

  // For biased
  unsigned int currentNumModules = 0;
  double biasedCost = 0.0;

  // For entropy bias correction
  double indexEntropyBiasCorrection = 0;
  double moduleEntropyBiasCorrection = 0;
  double m_totalDegree = 1;
  unsigned int m_numNodes = 0;
  bool m_networkCanBeLeft = false; // Only a sub-network can
};

// The one for a first-order network, final for OptimizerFor to call it without a lookup
class NodeMapEquation final : public BiasedMapEquation {};

} // namespace infomap

#endif // BIASED_MAPEQUATION_H_
