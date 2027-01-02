/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MEMCORRECTION_H_
#define MEMCORRECTION_H_

#include "ColumnarCorrection.h"
#include "MainModules.h"
#include "MoveCandidates.h"
#include "PhysicalFlows.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../core/IdVector.h"

#include <cstddef>
#include <memory>
#include <utility>

namespace infomap {

/**
 * The gain in a network of state nodes, where the states of a physical node in the same module have
 * one codeword.
 *
 * Both map equations have the flow of the leaf nodes only in the sum of its plogp, taken off the
 * codelength as it is. So to name physical nodes instead, that sum over the state nodes is added
 * again, and the sum over the physical nodes in each module is taken off.
 */
class MemCorrection final : public ColumnarCorrection {
public:
  // The physical node and the flow of each state node
  MemCorrection(const IdVector<int>& leafPhysical, IdVector<double> leafFlow);

  double termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const override;
  using ColumnarCorrection::termOf;
  bool readsLeafPartitionOnly() const override { return true; }
  std::unique_ptr<ColumnarCorrection> sliceForLeaves(const IdVector<int>& leaves) const override;
  const IdVector<int>* leafAttribute() const override { return &m_leafPhysical; }

  bool participatesInMoveLoop() const override { return true; }
  bool participatesInModuleMoves() const override { return true; }
  void setUnits(const IdVector<int>& leafToUnit, int numUnits) override;
  void resetUnitsToLeaves() override { m_unitPhysical.clear(); }
  double initMoveLoop(const IdVector<int>& unitModule, int numModules) override;
  double moveDelta(int unit, int oldModule, int newModule, VisitCache& visit) const override;
  void moveDeltas(int unit, int oldModule, const MoveCandidates& candidates, const IdVector<int>& unitModule, VisitCache& visit, double* deltas) const override;
  void prefetchMoveDeltas(int unit) const override;
  void applyMove(int unit, int oldModule, int newModule) override;

  // A state node can belong with the others of its physical node without a link to any of them, so
  // the module that has most of those is proposed
  bool proposesMoveTargets() const override { return true; }
  void prepareMoveTargets(int leaf, const IdVector<int>& leafModule) override;
  void proposeMoveTargets(int leaf, IdVector<int>& modules) const override;

  void prepareMerges(const IdVector<int>& leafModule, int numModules) override;
  double mergeDelta(int from, int into) const override;
  double mergeDeltaLowerBound(int from, int into) const override;
  void applyMerge(int from, int into) override;

private:
  // A physical node in a unit that is a group of state nodes
  struct PhysicalInUnit {
    int physical;
    double flow, flowLogFlow;
  };
  // The physical nodes of a module with their flow, in order, for the merges
  using PhysicalList = IdVector<std::pair<int, double>>;
  struct TotalFlow {
    double flow = 0.0, flowLogFlow = 0.0;
  };

  int numPhysical() const { return m_statesOf.size(); }
  bool unitsAreLeaves() const { return m_unitPhysical.empty(); }
  // Calls function(physical, flow) for each physical node of a unit
  template <typename Function>
  void forEachPhysical(int unit, Function function) const;

  double leafMoveDelta(int leaf, int oldModule, int newModule, VisitCache& visit) const;
  void leafMoveDeltas(int leaf, int oldModule, const MoveCandidates& candidates, const IdVector<int>& leafModule, VisitCache& visit, double* deltas) const;
  void unitMoveDeltas(int unit, int oldModule, const MoveCandidates& candidates, double* deltas) const;

  IdVector<int> m_leafPhysical; // Numbered from 0
  IdVector<double> m_leafFlow;
  Groups m_statesOf; // The state nodes of each physical node
  double m_leafFlowLogFlow = 0.0; // The sum over the state nodes

  IdVector<IdVector<PhysicalInUnit>> m_unitPhysical; // Empty if the units are state nodes
  IdVector<std::size_t> m_leafTableStart, m_unitTableStart;
  PhysicalFlows m_flows;
  MainModules m_mainModules;

  // Of each module, only for the merges
  IdVector<PhysicalList> m_modulePhysical;
  IdVector<TotalFlow> m_moduleTotal;
};

} // namespace infomap

#endif // MEMCORRECTION_H_
