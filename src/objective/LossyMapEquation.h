/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LOSSY_MAPEQUATION_H_
#define LOSSY_MAPEQUATION_H_

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION

#include "MapEquation.h"
#include "OptionalTerms.h"
#include "../core/FlowData.h"
#include <algorithm>
#include <limits>
#include <vector>

namespace infomap {

class InfoNode;

// Lossy map equation (rate-distortion): each module is standard or noise; a noise
// module shares one visit codeword across its members. With per-module loss l_i
// (the naming overhead the shared codeword removes) and entropy share H_i (the
// members' share of the walk's Markov entropy rate),
//   J_lambda = L_full - sum_i max(0, l_i - lambda * H_i),
// so the optimal type follows in closed form from the membership alone:
// noise iff l_i > lambda * H_i. The base class maintains L_full.
class LossyMapEquation final : public MapEquation<> {
  using Base = MapEquation<>;

public:
  using DeltaFlowDataType = DeltaFlow;

  double getModuleCodelength() const override { return moduleCodelength - m_sumCorrection; }

  double getCodelength() const override { return codelength - m_sumCorrection; } // J_lambda

  double getLossyRate() const override { return codelength - m_sumNoiseLoss; } // L_lossy

  double getLossyDistortion() const override { return m_sumNoiseEntropy; } // D

  // L_1 = H(p_alpha): the lossless one-level reference, captured in calcCodelength
  // of the root. Independent of lambda; used for reporting and relative savings.
  double getOneLevelLossless() const override { return m_oneLevelLossless; }

  // The largest modules that are noise now (c_i > 0). Whether a node gains
  // from joining a noise module does not depend on links to it, so such a move is
  // rarely among the neighbouring modules the core loop otherwise considers.
  void collectNoiseModules(const std::vector<ModuleFlowData>& moduleFlowData,
                           const std::vector<unsigned int>& moduleMembers,
                           std::vector<unsigned int>& noiseModules) const override;

  // Rank for seeding a noise module: naming cost minus lambda times transition
  // entropy, per unit flow. For a leaf node -log2(p_alpha) - lambda * h_alpha; for an
  // aggregated node the flow-weighted mean over its leaves. Zero-flow nodes rank last.
  double noiseRank(const InfoNode& node) const override;

  // The naming cost l_i = plogp(P_i) - sum_alpha plogp(p_alpha) exceeds lambda * H_i. The sums over
  // the leaf nodes (P_i, F_i, H_i) are carried on the module node by consolidateModules().
  bool isNoiseModule(const InfoNode& module) const override;

  // The lossless one does not depend on lambda. The search prices one module as any other instead.
  double referenceOneLevelCodelength(double /*oneLevelCodelength*/) const override { return m_oneLevelLossless; }

  void checkSupported(const Config& config) const override;

  void init(const Config& config) override;

  // For the transition entropy of each node
  bool readsLeafEdges() const override { return true; }

  // Keeps the flow on the self-links, which are no edges of the leaf nodes
  void initLeafNodes(InfoNode& root, const StateNetwork& network) override;

  void initNetwork(InfoNode& root) override;

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  OldSideTerms hoistOldSide(InfoNode& current,
                            DeltaFlow& oldModuleDelta,
                            std::vector<ModuleFlowData>& moduleFlowData) override;

  // At a high lambda, rounding the correction takes more than the margin of the bound
  bool boundsDeltaCodelength() const override { return m_lambda <= 2; }

  double lowerBoundOfDeltaCodelength(const DeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlow& newModuleDelta, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers) const override
  {
    return Base::lowerBoundOfDeltaCodelength(oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers)
        + leastCorrectionDelta(m_modules[oldModuleDelta.module], oldSide, newModuleDelta.module, moduleFlowData);
  }

  void lowerBoundsOfDeltaCodelength(const DeltaFlow& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlow* deltas, unsigned int count, const std::vector<ModuleFlowData>& moduleFlowData, std::vector<unsigned int>& moduleMembers, double* bounds) const override
  {
    Base::lowerBoundsOfDeltaCodelength(oldModuleDelta, oldSide, deltas, count, moduleFlowData, moduleMembers, bounds);
    for (unsigned int k = 0; k < count; ++k)
      bounds[k] += leastCorrectionDelta(m_modules[oldModuleDelta.module], oldSide, deltas[k].module, moduleFlowData);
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

  void consolidateModules(std::vector<InfoNode*>& modules) override;

private:
  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const override;

  // What a module adds to the codelength when its nodes are not told apart. The indices are those
  // of the flow of the modules in the optimizer.
  struct LossyTerms {
    double flowLogFlow = 0.0; // F_i, the sum of plogp(p_alpha) over the leaf nodes
    double entropy = 0.0; // H_i
    double plogpFlow = 0.0; // plogp(P_i) of its flow
    double correction = 0.0; // c_i
  };

  LossyTerms moduleTerms(double moduleFlow, double flowLogFlow, double entropy) const;

  // Correction c_i = max(0, l_i - lambda * H_i); the module is noise iff c_i > 0. The loss is
  // l_i = -sum_{alpha in i} p_alpha log2(p_alpha / P_i) = plogp(P_i) - F_i.
  double calcCorrection(double plogpFlow, double flowLogFlow, double entropy) const
  {
    return noiseModuleGain(plogpFlow, flowLogFlow, entropy, m_lambda);
  }

  // Add a module to the totals, or take it away with sign -1
  void addToSums(const LossyTerms& module, double sign);

  // The least that the corrections add to the change of the codelength, without a logarithm
  double leastCorrectionDelta(const LossyTerms& oldModule, const OldSideTerms& oldSide, unsigned int newModuleIndex, const std::vector<ModuleFlowData>& moduleFlowData) const
  {
    // The bound divides by the flow. Rounding can leave a flow below zero in a module when its
    // last node moves out, and the bound does not hold there. Such a move is priced exactly.
    constexpr double smallestFlow = 1e-12;
    const double newModuleFlow = moduleFlowData[newModuleIndex].flow;
    if (!(newModuleFlow > smallestFlow))
      return -std::numeric_limits<double>::infinity();

    const LossyTerms& newModule = m_modules[newModuleIndex];
    const double mostPlogpFlow = newModule.plogpFlow + infomath::plogpGrowthUpperBound(newModuleFlow, newModule.plogpFlow, oldSide.curFlow);
    const double mostCorrection = calcCorrection(mostPlogpFlow, newModule.flowLogFlow + oldSide.ownNodeTerm, newModule.entropy);
    return oldModule.correction + newModule.correction - oldSide.ownTerm - mostCorrection;
  }

  double m_lambda = 1.0;
  std::vector<double> m_selfLinkFlow; // By leaf node. Empty if no node has a self-link.
  std::vector<LossyTerms> m_modules;
  // Totals over all modules / noise modules.
  double m_sumCorrection = 0.0; // sum_i c_i  (J = codelength - m_sumCorrection)
  double m_sumNoiseLoss = 0.0; // sum over noise modules of l_i
  double m_sumNoiseEntropy = 0.0; // sum over noise modules of H_i
  mutable double m_oneLevelLossless = 0.0; // L_1 = H(p_alpha), set when scoring the root
};

} // namespace infomap

#endif // INFOMAP_FEATURE_LOSSY_MAP_EQUATION

#endif // LOSSY_MAPEQUATION_H_
