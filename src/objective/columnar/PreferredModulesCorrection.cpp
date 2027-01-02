/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PreferredModulesCorrection.h"
#include "StackCodelength.h"
#include "../OptionalTerms.h"
#include "../../core/columnar/ColumnarStack.h"

#include <algorithm>

namespace infomap {

double PreferredModulesCorrection::termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  if (!stack.hasModules())
    return 0.0;
  const double cost = preferredModulesCost(stack.numTopModules(), m_preferredNumModules);
  if (breakdown != nullptr)
    breakdown->rootTerm += cost;
  return cost;
}

std::unique_ptr<ColumnarCorrection> PreferredModulesCorrection::topLevelCopy() const
{
  return std::make_unique<PreferredModulesCorrection>(m_preferredNumModules);
}

double PreferredModulesCorrection::initMoveLoop(const IdVector<int>& unitModule, int numModules)
{
  m_numUnits.assign(numModules, 0);
  for (const int module : unitModule)
    ++m_numUnits[module];
  m_numModules = static_cast<int>(std::count_if(m_numUnits.begin(), m_numUnits.end(), [](int numUnits) { return numUnits > 0; }));
  return preferredModulesCost(m_numModules, m_preferredNumModules);
}

double PreferredModulesCorrection::changeIfNumModulesChanges(int change) const
{
  return change == 0 ? 0.0 : preferredModulesCost(m_numModules + change, m_preferredNumModules) - preferredModulesCost(m_numModules, m_preferredNumModules);
}

double PreferredModulesCorrection::moveDelta(int /*unit*/, int oldModule, int newModule, VisitCache& /*visit*/) const
{
  if (oldModule == newModule)
    return 0.0;
  const bool emptiesOld = m_numUnits[oldModule] == 1;
  const bool fillsNew = m_numUnits[newModule] == 0;
  return changeIfNumModulesChanges((fillsNew ? 1 : 0) - (emptiesOld ? 1 : 0));
}

void PreferredModulesCorrection::applyMove(int /*unit*/, int oldModule, int newModule)
{
  if (oldModule == newModule)
    return;
  if (m_numUnits[newModule]++ == 0)
    ++m_numModules;
  if (--m_numUnits[oldModule] == 0)
    --m_numModules;
}

double PreferredModulesCorrection::mergeDelta(int from, int into) const
{
  return changeIfNumModulesChanges(m_numUnits[from] > 0 && m_numUnits[into] > 0 ? -1 : 0);
}

void PreferredModulesCorrection::applyMerge(int from, int into)
{
  if (m_numUnits[from] > 0 && m_numUnits[into] > 0)
    --m_numModules;
  m_numUnits[into] += m_numUnits[from];
  m_numUnits[from] = 0;
}

} // namespace infomap
