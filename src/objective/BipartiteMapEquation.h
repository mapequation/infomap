/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef BIPARTITE_MAPEQUATION_H_
#define BIPARTITE_MAPEQUATION_H_

#include "MapEquation.h"
#include "MapEquationBase.h"
#include "../core/FlowData.h"
#include <vector>

namespace infomap {

class StateNetwork;
struct Config;
class InfoNode;

/**
 * The bipartite map equation with varying node-type memory, by C. Blöcker and M. Rosvall,
 * "Mapping flows on bipartite networks", Phys. Rev. E 102, 052305 (2020).
 *
 * A walk on a bipartite network is on the left and the right side by turns. A coder that
 * remembers the side has two codebooks where the map equation has one, each with shorter
 * codewords, and uses one for the steps to the left side and the other for those to the right.
 * It mistakes the side of a node at the node-type flipping rate a, so a node on the left with the
 * visit rate p takes (1 - a) p in the left codebook and a p in the right one. Without mistakes
 * the memory saves one bit per step, and at a = 1/2 this is the map equation.
 *
 * Each rate is thus a pair, and each x log x a sum over the pair. A pair is kept as its sum,
 * which is the rate of the map equation, and its difference, left minus right. In undirected
 * flow, a link within a module takes as much from both parts of the pair, so
 *  - the difference of a module is the sum of the differences of its nodes, whatever links there
 *    are between them,
 *  - a step out of a node goes to the other side, so the difference of the exit flow is that of
 *    the enter flow with the opposite sign, and
 *  - the difference of the enter flow is zero in all of an index codebook.
 */
class BipartiteMapEquation final : public MapEquation<> {
  using Base = MapEquation<>;

public:
  using DeltaFlowDataType = DeltaFlow;

  void checkSupported(const Config& config) const override;

  void init(const Config& config) override;

  // Set the differences of the leaf nodes from their flow
  void initLeafNodes(InfoNode& root, const StateNetwork& network, const NetworkFlow& flow) override;

  void useModulesAsNodes(InfoNode& root) override;

  // With full memory, a module of one node has one codeword on each side, which costs nothing.
  // Two nodes have more, and often it takes many nodes in a module to win that back, so a search
  // from single nodes can end where it starts. It finds a better start without the memory, which
  // is the standard map equation.
  bool startsSimplified() const override { return true; }
  void startSimplified(InfoNode& root) override;
  void endSimplified() override;

  // All that is kept per module is flow
  bool supportsParallelMoves() const override { return true; }

  void initNetwork(InfoNode& root) override;

  void initSubNetwork(InfoNode& root) override;

  void initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData) override;

  OldSideTerms hoistOldSide(InfoNode& current,
                            DeltaFlow& oldModuleDelta,
                            std::vector<ModuleFlowData>& moduleFlowData) override;

  double plogpOfCodewordUse(double use) const override;
  double plogpOfEnterFlow(const InfoNode& module) const override;

  // The bound is for one codebook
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

private:
  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const override;

  double calcCodelengthOnModuleOfModules(const InfoNode& parent) const override;

  // plogp of both parts of a pair
  double plogpOfPair(double sum, double difference) const;

  double plogpOfFlow(const InfoNode& node) const;

  ModuleTerms calcTerms(double enterFlow, double enterDifference, double flow, double flowDifference) const;
  ModuleTerms calcTerms(const FlowData& module) const;

  double m_flippingRate = 0.0;
  bool m_remembersNodeTypes = true;
  // The terms of the network with memory, while it is without
  double m_nodeTermWithMemory = 0.0;
  double m_exitTermWithMemory = 0.0;
};

} // namespace infomap

#endif // BIPARTITE_MAPEQUATION_H_
