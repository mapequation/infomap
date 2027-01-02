/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LayerRefinement.h"
#include "ColumnarProblem.h"
#include "ColumnarTwoLevel.h"
#include "PartialSeed.h"
#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../objective/columnar/StackCodelength.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <unordered_map>
#include <utility>

namespace infomap {

namespace {

  // Spreads the bits of a sum of hashes, before it is a part of another sum (splitmix64)
  std::uint64_t mixed(std::uint64_t x)
  {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
  }

  // Hashes of what is in the grandparents of the units of a level: which units, by the leaf nodes in
  // them, and which of those are in the same module
  class ContentHasher {
  public:
    ContentHasher() = default;
    ContentHasher(const ColumnarStack& stack, int k)
        : m_unitHash(stack.size(0))
    {
      std::uint64_t leaf = 0;
      for (std::uint64_t& hash : m_unitHash)
        hash = mixed(++leaf);
      for (int level = 0; level < k; ++level)
        m_unitHash = mixedSums(m_unitHash, stack.assign(level), stack.size(level + 1));
    }

    IdVector<std::uint64_t> ofGrandparents(const IdVector<int>& moduleOfUnit, const IdVector<int>& parentOfModule, int numGrandparents) const
    {
      const auto ofModules = mixedSums(m_unitHash, moduleOfUnit, static_cast<int>(parentOfModule.size()));
      return mixedSums(ofModules, parentOfModule, numGrandparents);
    }

  private:
    static IdVector<std::uint64_t> mixedSums(const IdVector<std::uint64_t>& hashes, const IdVector<int>& group, int numGroups)
    {
      IdVector<std::uint64_t> sums(numGroups, 0);
      for (std::size_t i = 0; i < hashes.size(); ++i)
        sums[group[i]] += hashes[i];
      std::transform(sums.begin(), sums.end(), sums.begin(), mixed);
      return sums;
    }

    IdVector<std::uint64_t> m_unitHash;
  };

  // The same modules with numbers from 0
  LeafPartition renumbered(const IdVector<int>& module)
  {
    LeafPartition partition;
    partition.module.reserve(module.size());
    std::unordered_map<int, int> newId;
    for (const int id : module)
      partition.module.push_back(newId.emplace(id, static_cast<int>(newId.size())).first->second);
    partition.numModules = static_cast<int>(newId.size());
    return partition;
  }

  // How much each grandparent of level k + 2 is charged with the new modules in it, less what it was
  // charged with the old ones
  IdVector<double> changeInGrandparents(int k, const StackBreakdown& before, const IdVector<int>& oldParent, const StackBreakdown& after, const IdVector<int>& newParent)
  {
    const IdVector<double>&oldTerm = before.moduleTerm[k + 1], &newTerm = after.moduleTerm[k + 1];
    IdVector<double> change = after.moduleTerm[k + 2];
    std::transform(change.begin(), change.end(), before.moduleTerm[k + 2].begin(), change.begin(), std::minus<double>());
    for (std::size_t module = 0; module < newParent.size(); ++module)
      change[newParent[module]] += newTerm[module];
    for (std::size_t module = 0; module < oldParent.size(); ++module)
      change[oldParent[module]] -= oldTerm[module];
    return change;
  }

} // namespace

// A level depends only on the levels next to it. So after the first sweep it is refined again only if
// one of those has changed.
void LayerRefinement::refine(HierarchyPartition& partition, int maxSweeps, double minSweepGain)
{
  const int numToRefine = std::max(0, partition.stack.numLevels() - 2);
  IdVector<char> isDue(numToRefine, 1);
  if (partition.leavesAreTuned && numToRefine > 0)
    isDue[0] = 0;
  // A level alone is as good after one sweep as after many
  const int lastSweep = numToRefine <= 1 ? 1 : maxSweeps;
  const double minGain = minSweepGain * partition.codelength;
  for (int sweep = 0; sweep < lastSweep; ++sweep) {
    m_problem.pollInterrupt();
    const double before = partition.codelength;
    bool isImproved = false;
    IdVector<char> isDueNext(numToRefine, 0);
    for (int k = 0; k < numToRefine; ++k) {
      if (!isDue[k] || !refineLevelAbove(partition, k, sweep == 0))
        continue;
      isImproved = true;
      if (k > 0)
        isDueNext[k - 1] = 1;
      if (k + 1 < numToRefine)
        isDueNext[k + 1] = 1;
    }
    if (!isImproved || (minGain > 0.0 && before - partition.codelength < minGain))
      return;
    isDue = std::move(isDueNext);
  }
}

bool LayerRefinement::refineLevelAbove(HierarchyPartition& partition, int k, bool isFirstSweep)
{
  return editIfShorter(partition, m_scores, [&](ColumnarStack& stack) { return regroupUnits(stack, k, isFirstSweep); });
}

void LayerRefinement::rebuildLeafModules(ColumnarStack& stack) const
{
  NewModules modules = searchInGrandparents(stack, 0, true, {});
  const int numModules = modules.size();
  stack.setModules(0, std::move(modules.moduleOfUnit), numModules, std::move(modules.parent));
}

// Returns whether any grandparent got shorter. If not the stack is left with modules that nobody
// wants.
bool LayerRefinement::regroupUnits(ColumnarStack& stack, int k, bool isFirstSweep)
{
  const int numGrandparents = stack.size(k + 2);
  if (static_cast<int>(m_searched.size()) <= k)
    m_searched.resize(k + 1);
  // The second search of a grandparent starts in another way than the first one, and can find what
  // that one missed. With leaf nodes it seldom does, and takes the longest, so there the first one
  // counts.
  const bool remembers = !isFirstSweep || k == 0;
  const ContentHasher hasher = remembers ? ContentHasher(stack, k) : ContentHasher();
  const Hashes oldContent = remembers ? hasher.ofGrandparents(stack.assign(k), stack.assign(k + 1), numGrandparents) : Hashes();

  const NewModules found = searchInGrandparents(stack, k, isFirstSweep, oldContent);
  const NewModules old { stack.assign(k), stack.assign(k + 1) };
  const StackBreakdown& before = m_scores.breakdownOf(stack);
  stack.setModules(k, found.moduleOfUnit, found.size(), found.parent);
  const StackBreakdown& after = m_scores.breakdownOf(stack);

  const IdVector<double> change = changeInGrandparents(k, before, old.parent, after, found.parent);
  const bool isAnyBetter = std::any_of(change.begin(), change.end(), [](double c) { return c < -minImprovement; });
  const auto isWorse = [&](int grandparent) { return change[grandparent] > minImprovement; };

  m_searched[k].clear();
  if (remembers) {
    const Hashes newContent = hasher.ofGrandparents(found.moduleOfUnit, found.parent, numGrandparents);
    for (int grandparent = 0; grandparent < numGrandparents; ++grandparent)
      m_searched[k].insert(isAnyBetter && !isWorse(grandparent) ? newContent[grandparent] : oldContent[grandparent]);
  }
  if (!isAnyBetter)
    return false;
  if (std::none_of(change.begin(), change.end(), [](double c) { return c > minImprovement; }))
    return true;

  // The grandparents that got worse have their old modules back
  NewModules mixed;
  mixed.moduleOfUnit.resize(stack.size(k));
  IdVector<int> idOfOld(old.size(), -1), idOfFound(found.size(), -1);
  for (int unit = 0; unit < stack.size(k); ++unit) {
    const int oldModule = old.moduleOfUnit[unit];
    const int grandparent = old.parent[oldModule];
    int& id = isWorse(grandparent) ? idOfOld[oldModule] : idOfFound[found.moduleOfUnit[unit]];
    if (id < 0) {
      id = mixed.size();
      mixed.parent.push_back(grandparent);
    }
    mixed.moduleOfUnit[unit] = id;
  }
  const int numModules = mixed.size();
  stack.setModules(k, std::move(mixed.moduleOfUnit), numModules, std::move(mixed.parent));
  return true;
}

LayerRefinement::NewModules LayerRefinement::searchInGrandparents(const ColumnarStack& stack, int k, bool isFirstSweep, const Hashes& content) const
{
  const Groups unitsOf(valuesAt(stack.assign(k + 1), stack.assign(k)), stack.size(k + 2));
  NewModules found;
  found.moduleOfUnit.assign(stack.size(k), -1);
  IdVector<int> localId(stack.size(k), -1);
  IdVector<int> units;
  for (int grandparent = 0; grandparent < unitsOf.size(); ++grandparent) {
    units.assign(unitsOf[grandparent].begin(), unitsOf[grandparent].end());
    if (units.empty())
      continue;
    const bool isSearched = !isFirstSweep && m_searched[k].count(content[grandparent]) != 0;
    found.add(units, isSearched ? renumbered(valuesAt(stack.assign(k), units)) : searchIn(stack, k, grandparent, units, isFirstSweep, localId), grandparent);
  }
  return found;
}

LeafPartition LayerRefinement::searchIn(const ColumnarStack& stack, int k, int grandparent, const IdVector<int>& units, bool isFirstSweep, IdVector<int>& localId) const
{
  const auto unitFlow = k == 0 ? ColumnarBoundaryFlow::UnitFlow::visits : ColumnarBoundaryFlow::UnitFlow::enters;
  ColumnarProblem part = m_problem.part(ColumnarBoundaryFlow::slice(stack.level(k), units, unitFlow, localId), stack.level(k + 2).exit[grandparent]);
  if (k == 0)
    part.addCorrectionsForLeaves(m_problem, units);

  // From the second sweep on the modules are worth to start from, and one pass over the units is
  // enough
  TwoLevelOptions options;
  IdVector<int> seed;
  if (!isFirstSweep) {
    options.maxTunePasses = 1;
    if (units.size() > 1) {
      seed = partialSeed(part.leaves(), valuesAt(stack.assign(k), units));
      options.start = &seed;
    }
  }
  return ColumnarTwoLevel(part).optimize(options);
}

void LayerRefinement::NewModules::add(const IdVector<int>& units, const LeafPartition& modulesOfUnits, int parentOfModules)
{
  const int first = size();
  for (std::size_t i = 0; i < units.size(); ++i)
    moduleOfUnit[units[i]] = first + modulesOfUnits.module[i];
  parent.insert(parent.end(), static_cast<std::size_t>(modulesOfUnits.numModules), parentOfModules);
}

} // namespace infomap
