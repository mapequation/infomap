/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModuleRenewal.h"

#include <algorithm>
#include <utility>

namespace infomap {

namespace {

  using infomath::plogp;

  constexpr double minImprovement = 1e-10;

  // The finalizer of splitmix64, which spreads the bits of numbers that are close
  std::uint64_t hashOf(std::uint64_t x)
  {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
  }

  // Of each group, from the hashes of what is in it in any order
  IdVector<std::uint64_t> hashesOfGroups(const IdVector<std::uint64_t>& hashes, const IdVector<int>& groupOf, int numGroups)
  {
    IdVector<std::uint64_t> result(numGroups, 0);
    for (std::size_t i = 0; i < hashes.size(); ++i)
      result[groupOf[i]] += hashes[i];
    for (std::uint64_t& hash : result)
      hash = hashOf(hash);
    return result;
  }

  IdVector<int> parentsOfModules(const UnitModules& modules, const IdVector<int>& parentOf)
  {
    IdVector<int> result(modules.numModules, 0);
    for (std::size_t unit = 0; unit < parentOf.size(); ++unit)
      result[modules.moduleOf[unit]] = parentOf[unit];
    return result;
  }

  // New modules for the units that are due, and the old ones for the others
  UnitModules findModulesOf(const IdVector<int>& units, const FlowGraph& graph, const UnitModules& old, MoveOptions options, SearchState& state)
  {
    IdVector<int> numberOf(graph.n, -1);
    for (std::size_t i = 0; i < units.size(); ++i)
      numberOf[units[i]] = static_cast<int>(i);
    const IdVector<int>& parentOf = *options.parents.parentOf;
    const IdVector<int> parentOfSelected = valuesAt(parentOf, units);
    options.parents.parentOf = &parentOfSelected;
    const UnitModules found = findModules(selectUnits(graph, units, numberOf, parentOf), options, state);

    // The old ones are numbered after the new
    UnitModules result;
    result.moduleOf.resize(graph.n);
    for (int unit = 0; unit < graph.n; ++unit)
      result.moduleOf[unit] = numberOf[unit] == -1 ? found.numModules + old.moduleOf[unit] : found.moduleOf[numberOf[unit]];
    const Renumbering renumbering(result.moduleOf, found.numModules + old.numModules);
    return { renumbering.of(result.moduleOf), renumbering.size() };
  }

  // Add the codelength of the modules in each parent, and of the parent itself, to `sums`, or take it off.
  // The last term of a parent is left out where it is the same whatever modules it has.
  void addCodelength(IdVector<double>& sums, double sign, const FlowGraph& modules, const IdVector<int>& parentOf, UnitKind kindOfUnits, const FlowGraph& parents)
  {
    IdVector<double> use(sums.size(), 0.0);
    IdVector<int> numModules(sums.size(), 0);
    for (int module = 0; module < modules.n; ++module) {
      const int parent = parentOf[module];
      use[parent] += modules.enterOf(module);
      ++numModules[parent];
      sums[parent] += sign * codelengthOfModule(modules, module, kindOfUnits);
    }
    for (std::size_t parent = 0; parent < sums.size(); ++parent) {
      if (numModules[parent] > 1)
        sums[parent] += sign * (plogp(parents.exit[parent] + use[parent]) - plogp(parents.exit[parent]));
      else
        sums[parent] += sign * plogp(parents.enterOf(static_cast<int>(parent)));
    }
  }

} // namespace

UnitModules findModules(const FlowGraph& graph, const MoveOptions& options, SearchState& state, int maxPasses, std::vector<UnitModules>* firstPasses)
{
  UnitModules found = singleModules(graph.n);
  moveUnits(graph, found, options, state);

  // The modules are then groups of the same units, and have the flow of those
  MoveOptions optionsOfModules = options;
  optionsOfModules.kind = UnitKind::nodes;
  optionsOfModules.maxSweeps = MoveOptions().maxSweeps;
  FlowGraph modules;
  IdVector<int> parentOf;
  for (int pass = 1; pass < maxPasses && found.numModules > 1; ++pass) {
    if (options.parents.parentOf != nullptr) {
      parentOf = parentsOfModules(found, *options.parents.parentOf);
      optionsOfModules.parents.parentOf = &parentOf;
    }
    modules = aggregate(graph, options.kind, found, options.parents.parentOf);
    UnitModules next = singleModules(modules.n);
    const double gain = moveUnits(modules, next, optionsOfModules, state);
    if (next.numModules == found.numModules || gain < 1e-6)
      break;
    const bool isLast = gain < 1e-4 || next.numModules > 0.99 * found.numModules;
    found = { valuesAt(next.moduleOf, found.moduleOf), next.numModules };
    if (firstPasses != nullptr && pass <= 2)
      firstPasses->push_back(found);
    if (isLast)
      break;
  }
  return found;
}

void ModuleRenewal::renew(GroupHierarchy& hierarchy, int fromLevel, SearchState& state)
{
  m_searched.resize(std::max(m_searched.size(), static_cast<std::size_t>(hierarchy.topLevel())));
  Hashes hashOfUnit(hierarchy.level(0).n);
  for (std::size_t node = 0; node < hashOfUnit.size(); ++node)
    hashOfUnit[node] = hashOf(node);
  for (int k = 0; k + 1 < hierarchy.topLevel(); ++k) {
    if (k >= fromLevel)
      renewLevel(hierarchy, k, hashOfUnit, state);
    hashOfUnit = hashesOfGroups(hashOfUnit, hierarchy.moduleOf(k), hierarchy.level(k + 1).n);
  }
}

void ModuleRenewal::renewLevel(GroupHierarchy& hierarchy, int k, const Hashes& hashOfUnit, SearchState& state)
{
  // The modules on level k + 1 are searched for in each of the parents on level k + 2
  const FlowGraph& graph = hierarchy.level(k);
  const FlowGraph& oldModules = hierarchy.level(k + 1);
  const FlowGraph& parents = hierarchy.level(k + 2);
  const IdVector<int>& oldModuleOf = hierarchy.moduleOf(k);
  const IdVector<int>& parentOfOld = hierarchy.moduleOf(k + 1);
  const IdVector<int> parentOf = valuesAt(parentOfOld, oldModuleOf);

  auto& searched = m_searched[static_cast<std::size_t>(k)];
  const Hashes oldContents = hashesOfGroups(hashesOfGroups(hashOfUnit, oldModuleOf, oldModules.n), parentOfOld, parents.n);
  IdVector<int> unitsDue;
  for (int unit = 0; unit < graph.n; ++unit) {
    if (searched.count(oldContents[parentOf[unit]]) == 0)
      unitsDue.push_back(unit);
  }
  if (unitsDue.empty())
    return;

  MoveOptions options;
  options.kind = GroupHierarchy::kindOf(k);
  options.singlesAreFree = options.kind == UnitKind::modules;
  options.parents = { &parentOf, &parents.exit, parents.n };
  // To select units is only worth it if there are fewer of them
  const bool areMostDue = static_cast<double>(unitsDue.size()) > 0.7 * graph.n;
  UnitModules found = areMostDue ? findModules(graph, options, state) : findModulesOf(unitsDue, graph, { oldModuleOf, oldModules.n }, options, state);

  const IdVector<int> parentOfFound = parentsOfModules(found, parentOf);
  IdVector<double> change(parents.n, 0.0); // Of the codelength, for each parent
  addCodelength(change, 1.0, aggregate(graph, options.kind, found, nullptr, false), parentOfFound, options.kind, parents);
  addCodelength(change, -1.0, oldModules, parentOfOld, options.kind, parents);

  const Hashes newContents = hashesOfGroups(hashesOfGroups(hashOfUnit, found.moduleOf, found.numModules), parentOfFound, parents.n);
  bool isAnyBetter = false;
  for (int parent = 0; parent < parents.n; ++parent) {
    const bool isBetter = change[parent] < -minImprovement;
    searched.insert(isBetter ? newContents[parent] : oldContents[parent]);
    isAnyBetter = isAnyBetter || isBetter;
  }
  if (!isAnyBetter)
    return;

  for (int unit = 0; unit < graph.n; ++unit) {
    if (change[parentOf[unit]] >= -minImprovement)
      found.moduleOf[unit] = found.numModules + oldModuleOf[unit];
  }
  const Renumbering renumbering(found.moduleOf, found.numModules + oldModules.n);
  hierarchy.setModules(k, { renumbering.of(found.moduleOf), renumbering.size() });
}

} // namespace infomap
