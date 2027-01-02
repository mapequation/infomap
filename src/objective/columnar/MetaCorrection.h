/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef METACORRECTION_H_
#define METACORRECTION_H_

#include "ColumnarCorrection.h"
#include "../../core/IdVector.h"

#include <memory>
#include <unordered_map>
#include <utility>

namespace infomap {

/**
 * The cost of coding the metadata: for each of the lowest modules the entropy of the categories of
 * its nodes, times the flow of the module and the metadata rate.
 */
class MetaCorrection final : public ColumnarCorrection {
public:
  // The weight of a leaf node is its flow, or the same for all if they are not weighted by flow
  MetaCorrection(IdVector<int> leafCategory, IdVector<double> leafWeight, double metaDataRate)
      : m_leafCategory(std::move(leafCategory)), m_leafWeight(std::move(leafWeight)), m_metaDataRate(metaDataRate) {}

  double termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const override;
  using ColumnarCorrection::termOf;
  bool readsLeafPartitionOnly() const override { return true; }
  std::unique_ptr<ColumnarCorrection> sliceForLeaves(const IdVector<int>& leaves) const override;
  const IdVector<int>* leafAttribute() const override { return &m_leafCategory; }

  bool participatesInMoveLoop() const override { return true; }
  bool participatesInModuleMoves() const override { return true; }
  void setUnits(const IdVector<int>& leafToUnit, int numUnits) override;
  void resetUnitsToLeaves() override;
  double initMoveLoop(const IdVector<int>& unitModule, int numModules) override;
  double moveDelta(int unit, int oldModule, int newModule, VisitCache& visit) const override;
  void applyMove(int unit, int oldModule, int newModule) override;

  double mergeDelta(int from, int into) const override;
  double mergeDeltaLowerBound(int from, int into) const override;
  void applyMerge(int from, int into) override;

private:
  bool unitsAreLeaves() const { return m_unitCategories.empty(); }
  double unitWeight(int unit) const { return unitsAreLeaves() ? m_leafWeight[unit] : m_unitWeight[unit]; }
  // Calls function(category, weight) for each category of a unit
  template <typename Function>
  void forEachCategory(int unit, Function function) const;

  double weightIn(int module, int category) const;
  double leafMoveDelta(int leaf, int oldModule, int newModule, VisitCache& visit) const;

  IdVector<int> m_leafCategory;
  IdVector<double> m_leafWeight;
  double m_metaDataRate;

  // Of each unit the weight and, in order, the categories with their weight. Empty if the units are
  // leaf nodes.
  IdVector<double> m_unitWeight;
  IdVector<IdVector<std::pair<int, double>>> m_unitCategories;

  // The same for each module
  IdVector<double> m_moduleWeight;
  IdVector<std::unordered_map<int, double>> m_moduleCategories;
};

} // namespace infomap

#endif // METACORRECTION_H_
