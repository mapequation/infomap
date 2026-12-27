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
#include "FlowData.h"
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

  // Modules that are noise now (c_i > 0), largest flow first, at most maxCount.
  // The optimizer offers them as move targets to every node. Whether a node gains
  // from joining a noise module does not depend on links to it, so such a move is
  // rarely among the neighbouring modules the core loop otherwise considers.
  void collectNoiseModules(const std::vector<ModuleFlowData>& moduleFlowData,
                           const std::vector<unsigned int>& moduleMembers,
                           std::vector<unsigned int>& noiseModules,
                           unsigned int maxCount) const;

  // Rank for seeding a noise module: naming cost minus lambda times transition
  // entropy, per unit flow. For a leaf node -log2(p_alpha) - lambda * h_alpha; for an
  // aggregated node the flow-weighted mean over its leaves. Zero-flow nodes rank last.
  double noiseRank(const InfoNode& node) const;

  void init(const Config& config) override;

  void initNetwork(InfoNode& root) override;

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  bool boundsDeltaCodelength() const override { return false; }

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

  // l_i = -sum_{alpha in i} p_alpha log2(p_alpha / P_i) = plogp(P_i) - sum plogp(p_alpha),
  // for a module with member flow P_i and member-leaf sum F_i of plogp(p_alpha).
  double calcLoss(double moduleFlow, double flowLogFlow) const;

  // Correction c_i = max(0, l_i - lambda * H_i); the module is noise iff c_i > 0.
  double calcCorrection(double moduleFlow, double flowLogFlow, double entropy) const;

  double m_lambda = 1.0;
  // Per-module aggregates, indexed like the optimizer's m_moduleFlowData.
  std::vector<double> m_moduleEntropy; // H_i
  std::vector<double> m_moduleFlowLogFlow; // F_i
  // Totals over all modules / noise modules.
  double m_sumCorrection = 0.0; // sum_i c_i  (J = codelength - m_sumCorrection)
  double m_sumNoiseLoss = 0.0; // sum over noise modules of l_i
  double m_sumNoiseEntropy = 0.0; // sum over noise modules of H_i
  mutable double m_oneLevelLossless = 0.0; // L_1 = H(p_alpha), set when scoring the root
};

} // namespace infomap

#endif // INFOMAP_FEATURE_LOSSY_MAP_EQUATION

#endif // LOSSY_MAPEQUATION_H_
