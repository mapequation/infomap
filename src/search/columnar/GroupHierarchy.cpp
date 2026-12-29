/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "GroupHierarchy.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace infomap {

using infomath::plogp;

double codelengthOfModule(const FlowGraph& modules, int module, UnitKind kindOfUnits)
{
  const bool ofNodes = kindOfUnits == UnitKind::nodes;
  if (!ofNodes && modules.numUnits[module] <= 1)
    return 0.0;
  const double exit = modules.exit[module];
  return plogp(exit + modules.flow[module]) - plogp(exit) - plogp(modules.enterOf(module))
      + (ofNodes && !modules.codewordTerm.empty() ? modules.codewordTerm[module] : 0.0);
}

double GroupHierarchy::codelengthFrom(int level) const
{
  double sum = plogp(m_levels.back().totalEnterFlow());
  for (int k = level; k <= topLevel(); ++k) {
    for (int module = 0; module < this->level(k).n; ++module)
      sum += codelengthOfModule(this->level(k), module, kindOf(k - 1));
  }
  return sum;
}

double GroupHierarchy::codelength() const
{
  double sum = codelengthFrom(1);
  if (!m_levels.front().havePhysicalNodes()) {
    for (const double flow : m_levels.front().flow)
      sum -= plogp(flow);
  }
  return sum;
}

void GroupHierarchy::setModules(int k, UnitModules modules)
{
  if (k == topLevel()) {
    m_moduleOf.emplace_back();
    m_levels.emplace_back();
  } else if (k + 1 < topLevel()) {
    IdVector<int> above(modules.numModules);
    for (int unit = 0; unit < level(k).n; ++unit)
      above[modules.moduleOf[unit]] = moduleOf(k + 1)[moduleOf(k)[unit]];
    m_moduleOf[static_cast<std::size_t>(k) + 1] = std::move(above);
  }
  m_levels[static_cast<std::size_t>(k) + 1] = aggregate(level(k), kindOf(k), modules);
  m_moduleOf[static_cast<std::size_t>(k)] = std::move(modules.moduleOf);
  if (k + 1 < topLevel())
    countUnits(k + 2);
}

// The modules above others that have changed have the same nodes as before, but not the same modules
void GroupHierarchy::countUnits(int k)
{
  FlowGraph& modules = m_levels[static_cast<std::size_t>(k)];
  std::fill(modules.flow.begin(), modules.flow.end(), 0.0);
  std::fill(modules.numUnits.begin(), modules.numUnits.end(), 0);
  const FlowGraph& units = level(k - 1);
  for (int unit = 0; unit < units.n; ++unit) {
    const int module = moduleOf(k - 1)[unit];
    modules.flow[module] += units.useOf(unit, kindOf(k - 1));
    ++modules.numUnits[module];
  }
}

void GroupHierarchy::setAllModules(std::vector<IdVector<int>> moduleOf)
{
  m_moduleOf = std::move(moduleOf);
  rebuild();
}

void GroupHierarchy::rebuild()
{
  for (std::size_t k = 0; k < m_moduleOf.size(); ++k) {
    const Renumbering renumbering(m_moduleOf[k], m_levels[k + 1].n);
    UnitModules modules { renumbering.of(m_moduleOf[k]), renumbering.size() };
    if (k + 1 < m_moduleOf.size()) {
      IdVector<int> above(modules.numModules);
      for (int module = 0; module < m_levels[k + 1].n; ++module) {
        if (renumbering[module] != -1)
          above[renumbering[module]] = m_moduleOf[k + 1][module];
      }
      m_moduleOf[k + 1] = std::move(above);
    }
    m_levels[k + 1] = aggregate(m_levels[k], kindOf(static_cast<int>(k)), modules);
    m_moduleOf[k] = std::move(modules.moduleOf);
  }
  // One top module with everything in it is no more than another root
  while (topLevel() > 1 && m_levels.back().n == 1)
    takeLevelsAbove(topLevel() - 1);
}

GroupHierarchy::UpperLevels GroupHierarchy::takeLevelsAbove(int k)
{
  UpperLevels upper;
  const auto firstLevel = m_levels.begin() + k + 1;
  const auto firstModuleOf = m_moduleOf.begin() + k;
  upper.levels.assign(std::make_move_iterator(firstLevel), std::make_move_iterator(m_levels.end()));
  upper.moduleOf.assign(std::make_move_iterator(firstModuleOf), std::make_move_iterator(m_moduleOf.end()));
  m_levels.erase(firstLevel, m_levels.end());
  m_moduleOf.erase(firstModuleOf, m_moduleOf.end());
  return upper;
}

void GroupHierarchy::addLevels(UpperLevels upper)
{
  std::move(upper.levels.begin(), upper.levels.end(), std::back_inserter(m_levels));
  std::move(upper.moduleOf.begin(), upper.moduleOf.end(), std::back_inserter(m_moduleOf));
}

void GroupHierarchy::dissolveModules(LoneModules loneModules)
{
  // To dissolve a module changes what the modules in it and above it give
  bool isAnyDissolved = true;
  while (isAnyDissolved) {
    isAnyDissolved = false;
    for (int k = 2; k <= topLevel(); ++k)
      isAnyDissolved = dissolveModules(k, loneModules) || isAnyDissolved;
  }
}

bool GroupHierarchy::dissolveModules(int k, LoneModules loneModules)
{
  const FlowGraph& modules = level(k);
  const bool isTop = k == topLevel();
  // Of the modules above, which get the units of those that are dissolved
  IdVector<double> flow(1, modules.totalEnterFlow());
  IdVector<int> numUnits(1, modules.n);
  if (!isTop) {
    flow = level(k + 1).flow;
    numUnits = level(k + 1).numUnits;
  }
  IdVector<char> isDissolved(modules.n, 0);
  bool any = false;
  for (int module = 0; module < modules.n; ++module) {
    const int parent = isTop ? 0 : moduleOf(k)[module];
    const bool isAlone = numUnits[parent] == 1;
    if (modules.numUnits[module] <= 1 || (isAlone && (isTop || loneModules == LoneModules::keep)))
      continue;
    const double exit = isTop ? 0.0 : level(k + 1).exit[parent];
    const double flowAfter = flow[parent] + modules.flow[module] - modules.enterOf(module);
    if (!isAlone && plogp(exit + flowAfter) - plogp(exit + flow[parent]) - codelengthOfModule(modules, module, UnitKind::modules) > -1e-12)
      continue;
    flow[parent] = flowAfter;
    numUnits[parent] += modules.numUnits[module] - 1;
    isDissolved[module] = 1;
    any = true;
  }
  if (!any)
    return false;

  // Each unit of a dissolved module gets a module of its own on this level, which has no codelength
  const IdVector<int>& before = moduleOf(k - 1);
  UnitModules after;
  after.moduleOf.resize(before.size());
  IdVector<int> newId(modules.n, -1);
  for (std::size_t unit = 0; unit < before.size(); ++unit) {
    int own = -1;
    int& id = isDissolved[before[unit]] != 0 ? own : newId[before[unit]];
    if (id == -1)
      id = after.numModules++;
    after.moduleOf[unit] = id;
  }
  setModules(k - 1, std::move(after));
  return true;
}

void GroupHierarchy::joinModules()
{
  if (topLevel() < 2)
    return;
  // From the lowest level and up, what each module would be with all of its nodes in one module, and
  // the shortest codelength of all that is in it
  FlowGraph joined;
  joined.n = level(1).n;
  joined.flow = level(1).flow;
  joined.exit.assign(joined.n, 0.0);
  joined.numPhysicalNodes = level(1).numPhysicalNodes;
  joined.firstPartOf = level(1).firstPartOf;
  joined.physicalNode = level(1).physicalNode;
  joined.partFlow = level(1).partFlow;
  joined.firstLink.assign(joined.n + 1, 0);
  IdVector<double> shortest(joined.n);
  for (int module = 0; module < joined.n; ++module)
    shortest[module] = codelengthOfModule(level(1), module, UnitKind::nodes);

  std::vector<IdVector<char>> isJoined(static_cast<std::size_t>(topLevel()) + 1);
  bool any = false;
  for (int k = 2; k <= topLevel(); ++k) {
    const FlowGraph& modules = level(k);
    joined = aggregate(joined, UnitKind::nodes, { moduleOf(k - 1), modules.n }, nullptr, false);
    joined.firstLink.assign(joined.n + 1, 0);
    IdVector<double> shortestAbove(modules.n, 0.0);
    for (std::size_t unit = 0; unit < shortest.size(); ++unit)
      shortestAbove[moduleOf(k - 1)[unit]] += shortest[unit];
    auto& isJoinedHere = isJoined[static_cast<std::size_t>(k)];
    isJoinedHere.assign(modules.n, 0);
    for (int module = 0; module < modules.n; ++module) {
      shortestAbove[module] += codelengthOfModule(modules, module, UnitKind::modules);
      const double exit = modules.exit[module];
      const double after = plogp(exit + joined.flow[module]) - plogp(exit) - plogp(modules.enterOf(module))
          + (joined.codewordTerm.empty() ? 0.0 : joined.codewordTerm[module]);
      if (after < shortestAbove[module] - 1e-12) {
        shortestAbove[module] = after;
        isJoinedHere[module] = 1;
        any = true;
      }
    }
    shortest = std::move(shortestAbove);
  }
  if (!any)
    return;

  // From the top and down. All modules of a level that are inside the same joined one become the first of
  // them. `replacedBy` has the module that each one of the level above becomes.
  IdVector<char> isInside = std::move(isJoined.back());
  IdVector<int> replacedBy = singleModules(level(topLevel()).n).moduleOf;
  for (int k = topLevel() - 1; k >= 1; --k) {
    IdVector<int>& above = m_moduleOf[static_cast<std::size_t>(k)];
    const int n = level(k).n;
    IdVector<int> firstIn(level(k + 1).n, -1);
    IdVector<int> replacement(n);
    IdVector<char> isInsideHere(n);
    for (int module = 0; module < n; ++module) {
      const bool isInJoined = isInside[above[module]] != 0;
      above[module] = replacedBy[above[module]];
      int& first = firstIn[above[module]];
      if (isInJoined && first == -1)
        first = module;
      replacement[module] = isInJoined ? first : module;
      isInsideHere[module] = isInJoined || (k > 1 && isJoined[static_cast<std::size_t>(k)][module] != 0) ? 1 : 0;
    }
    isInside = std::move(isInsideHere);
    replacedBy = std::move(replacement);
  }
  for (int& module : m_moduleOf.front())
    module = replacedBy[module];
  rebuild();
}

IdVector<int> GroupHierarchy::sortByPath()
{
  IdVector<int> order; // Of the units of the level above
  for (std::size_t k = m_moduleOf.size(); k-- > 0;) {
    IdVector<int>& moduleOf = m_moduleOf[k];
    if (!order.empty()) {
      IdVector<int> newId(order.size());
      for (std::size_t i = 0; i < order.size(); ++i)
        newId[order[i]] = static_cast<int>(i);
      moduleOf = valuesAt(newId, moduleOf);
    }
    const Groups units(moduleOf, m_levels[k + 1].n);
    order = units.units();
    moduleOf = valuesAt(moduleOf, order);
    m_levels[k].reorder(order);
  }
  return order;
}

} // namespace infomap
