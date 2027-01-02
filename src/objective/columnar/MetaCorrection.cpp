/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MetaCorrection.h"
#include "ColumnarMapEquation.h"
#include "StackCodelength.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../core/columnar/ColumnarStack.h"
#include "../../utils/infomath.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace infomap {

using infomath::plogp;

namespace {

  constexpr double smallestWeight = 1e-16; // What rounding can leave of a category that is gone

  // The change of x log x if x grows
  double growth(double x, double added) { return plogp(x + added) - plogp(x); }

} // namespace

// The entropy times the weight is plogp of the weight less the sum of plogp of the weight of each
// category, which is what is added up here.

double MetaCorrection::termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  if (!stack.hasModules())
    return 0.0;
  IdVector<double> moduleWeight(stack.size(1), 0.0);
  std::unordered_map<std::uint64_t, double> categoryWeight; // By module and category
  for (int leaf = 0; leaf < stack.size(0); ++leaf) {
    const auto module = static_cast<std::uint32_t>(stack.leafModule(leaf));
    const auto category = static_cast<std::uint32_t>(m_leafCategory[leaf]);
    moduleWeight[module] += m_leafWeight[leaf];
    categoryWeight[static_cast<std::uint64_t>(module) << 32U | category] += m_leafWeight[leaf];
  }

  double total = 0.0;
  for (const double weight : moduleWeight)
    total += plogp(weight);
  for (const auto& category : categoryWeight)
    total -= plogp(category.second);

  if (breakdown != nullptr) {
    auto& terms = breakdown->moduleTerm[1];
    for (int module = 0; module < stack.size(1); ++module)
      terms[module] += m_metaDataRate * plogp(moduleWeight[module]);
    for (const auto& category : categoryWeight)
      terms[category.first >> 32U] -= m_metaDataRate * plogp(category.second);
  }
  return m_metaDataRate * total;
}

std::unique_ptr<ColumnarCorrection> MetaCorrection::sliceForLeaves(const IdVector<int>& leaves) const
{
  return std::make_unique<MetaCorrection>(valuesAt(m_leafCategory, leaves), valuesAt(m_leafWeight, leaves), m_metaDataRate);
}

void MetaCorrection::setUnits(const IdVector<int>& leafToUnit, int numUnits)
{
  m_unitWeight.assign(numUnits, 0.0);
  IdVector<std::unordered_map<int, double>> categories(numUnits);
  for (std::size_t leaf = 0; leaf < leafToUnit.size(); ++leaf) {
    m_unitWeight[leafToUnit[leaf]] += m_leafWeight[leaf];
    categories[leafToUnit[leaf]][m_leafCategory[leaf]] += m_leafWeight[leaf];
  }
  m_unitCategories.assign(numUnits, {});
  for (int unit = 0; unit < numUnits; ++unit) {
    m_unitCategories[unit].assign(categories[unit].begin(), categories[unit].end());
    std::sort(m_unitCategories[unit].begin(), m_unitCategories[unit].end());
  }
}

void MetaCorrection::resetUnitsToLeaves()
{
  m_unitCategories.clear();
  m_unitWeight.clear();
}

template <typename Function>
void MetaCorrection::forEachCategory(int unit, Function function) const
{
  if (unitsAreLeaves()) {
    function(m_leafCategory[unit], m_leafWeight[unit]);
    return;
  }
  for (const auto& category : m_unitCategories[unit])
    function(category.first, category.second);
}

double MetaCorrection::initMoveLoop(const IdVector<int>& unitModule, int numModules)
{
  m_moduleWeight.assign(numModules, 0.0);
  m_moduleCategories.assign(numModules, {});
  for (int unit = 0; unit < static_cast<int>(unitModule.size()); ++unit) {
    const int module = unitModule[unit];
    m_moduleWeight[module] += unitWeight(unit);
    forEachCategory(unit, [&](int category, double weight) { m_moduleCategories[module][category] += weight; });
  }

  double total = 0.0;
  for (const double weight : m_moduleWeight)
    total += plogp(weight);
  for (const auto& categories : m_moduleCategories)
    for (const auto& category : categories)
      total -= plogp(category.second);
  return m_metaDataRate * total;
}

double MetaCorrection::weightIn(int module, int category) const
{
  const auto& categories = m_moduleCategories[module];
  const auto it = categories.find(category);
  return it == categories.end() ? 0.0 : it->second;
}

double MetaCorrection::moveDelta(int unit, int oldModule, int newModule, VisitCache& visit) const
{
  if (oldModule == newModule)
    return 0.0;
  if (unitsAreLeaves())
    return leafMoveDelta(unit, oldModule, newModule, visit);
  double delta = growth(m_moduleWeight[oldModule], -unitWeight(unit)) + growth(m_moduleWeight[newModule], unitWeight(unit));
  forEachCategory(unit, [&](int category, double weight) {
    delta -= growth(weightIn(oldModule, category), -weight) + growth(weightIn(newModule, category), weight);
  });
  return m_metaDataRate * delta;
}

double MetaCorrection::leafMoveDelta(int leaf, int oldModule, int newModule, VisitCache& visit) const
{
  const int category = m_leafCategory[leaf];
  const double weight = m_leafWeight[leaf];
  if (!visit.filled) {
    visit.oldTerm = growth(m_moduleWeight[oldModule], -weight) - growth(weightIn(oldModule, category), -weight);
    visit.unitTerm = plogp(weight);
    visit.filled = true;
  }
  // Most modules do not have the category, and then its term is that of the leaf node
  const double inNew = weightIn(newModule, category);
  const double newTerm = growth(m_moduleWeight[newModule], weight) - (inNew == 0.0 ? visit.unitTerm : growth(inNew, weight));
  return m_metaDataRate * (visit.oldTerm + newTerm);
}

void MetaCorrection::applyMove(int unit, int oldModule, int newModule)
{
  if (oldModule == newModule)
    return;
  m_moduleWeight[oldModule] -= unitWeight(unit);
  m_moduleWeight[newModule] += unitWeight(unit);
  auto& oldCategories = m_moduleCategories[oldModule];
  auto& newCategories = m_moduleCategories[newModule];
  forEachCategory(unit, [&](int category, double weight) {
    const auto it = oldCategories.find(category);
    if (it != oldCategories.end()) {
      it->second -= weight;
      if (it->second <= smallestWeight)
        oldCategories.erase(it);
    }
    newCategories[category] += weight;
  });
}

double MetaCorrection::mergeDelta(int from, int into) const
{
  const auto change = [](double a, double b) { return plogp(a + b) - plogp(a) - plogp(b); };
  double delta = change(m_moduleWeight[from], m_moduleWeight[into]);
  // A category that only one of them has keeps its term
  const auto& categoriesInto = m_moduleCategories[into];
  for (const auto& category : m_moduleCategories[from]) {
    const auto it = categoriesInto.find(category.first);
    if (it != categoriesInto.end())
      delta -= change(category.second, it->second);
  }
  return m_metaDataRate * delta;
}

double MetaCorrection::mergeDeltaLowerBound(int from, int into) const
{
  // Zero, as the entropy of two modules together is at least what it is apart, less the rounding
  return -m_metaDataRate * boundRounding * (1.0 + m_moduleWeight[from] + m_moduleWeight[into]);
}

void MetaCorrection::applyMerge(int from, int into)
{
  m_moduleWeight[into] += m_moduleWeight[from];
  m_moduleWeight[from] = 0.0;
  for (const auto& category : m_moduleCategories[from])
    m_moduleCategories[into][category.first] += category.second;
  m_moduleCategories[from].clear();
}

} // namespace infomap
