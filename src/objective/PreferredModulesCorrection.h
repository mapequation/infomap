/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PREFERREDMODULESCORRECTION_H_
#define PREFERREDMODULESCORRECTION_H_

#include "ColumnarCorrection.h"
#include "../core/IdVector.h"

#include <cstdlib>
#include <memory>

namespace infomap {

/**
 * The cost of missing the preferred number of top modules: one bit for each module too many or too
 * few. The number is for the whole network, so this has no part in a search in a part of it.
 */
class PreferredModulesCorrection final : public ColumnarCorrection {
public:
  explicit PreferredModulesCorrection(int preferredNumModules) : m_preferredNumModules(preferredNumModules) {}

  static double costOf(int numModules, int preferredNumModules) { return std::abs(numModules - preferredNumModules); }

  double termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const override;
  using ColumnarCorrection::termOf;

  bool chargesTopLevelOnly() const override { return true; }
  int targetTopModules() const override { return m_preferredNumModules; }
  std::unique_ptr<ColumnarCorrection> topLevelCopy() const override;

  bool participatesInMoveLoop() const override { return true; }
  // It counts modules, which is the same whatever the units are
  bool participatesInModuleMoves() const override { return true; }
  double initMoveLoop(const IdVector<int>& unitModule, int numModules) override;
  double moveDelta(int unit, int oldModule, int newModule, VisitCache& visit) const override;
  void applyMove(int unit, int oldModule, int newModule) override;

  double mergeDelta(int from, int into) const override;
  void applyMerge(int from, int into) override;

private:
  double changeIfNumModulesChanges(int change) const;

  int m_preferredNumModules;
  IdVector<int> m_numUnits; // Of each module
  int m_numModules = 0; // With units
};

} // namespace infomap

#endif // PREFERREDMODULESCORRECTION_H_
