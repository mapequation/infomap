/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

// The composable objective corrections (ColumnarCorrection implementations):
// entropy bias, preferred number of modules, metadata, memory/physical codebook,
// and lossy. Each is an additive term on the base map equation plus, where the
// objective shapes the leaf partition, the move-loop and merge hooks that make
// the search itself correction-aware. No search machinery lives here.

#include "ColumnarMapEquation.h"
#include "ColumnarTuning.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {

using namespace columnar;

double BiasedEntropyCorrection::hierarchicalCorrection(const ColumnarStackView& core, StackBreakdown* breakdown) const
{
  // Sum of childDegree over all internal nodes incl. root == count of non-root
  // nodes == sum of every level's size (leaves + modules at all levels). Each
  // internal node owns one codebook, holding a codeword per child plus an exit
  // codeword, so childDegree is its free-parameter count -- except where the exit
  // codeword cannot exist: the root (an index codebook is never exited) and any
  // module that is its parent's only child all the way up, which at this level of
  // the stack means every level of size one. Those own one parameter less.
  long long nonRootNodes = 0;
  const unsigned int levels = core.hierNumLevels();
  for (unsigned int k = 0; k < levels; ++k)
    nonRootNodes += core.hierLevelSize(static_cast<int>(k));

  const int topLevel = static_cast<int>(levels) - 1;
  long long noExitCodeword = 1; // the root
  for (int k = topLevel; k >= 1; --k) {
    if (core.hierLevelSize(k) != 1)
      break;
    ++noExitCodeword;
  }
  const long long freeParameters = std::max(nonRootNodes - noExitCodeword, 0LL);

  // Per-node split: the identity above IS a per-node sum, so charge each internal
  // node its own childDegree -- the same attribution BiasedMapEquation::calcCodelength
  // makes on the object-oriented tree. Reporting only; the total is unchanged.
  if (breakdown != nullptr) {
    const double perParameter = m_multiplier / (2.0 * m_totalDegree * std::log(2.0));
    for (int k = 1; k <= topLevel; ++k) {
      const int childCount = core.hierLevelSize(k - 1);
      for (int c = 0; c < childCount; ++c)
        breakdown->moduleTerm[static_cast<std::size_t>(k)][static_cast<std::size_t>(core.hierUnitParent(k - 1, c))] += perParameter;
      if (core.hierLevelSize(k) == 1)
        breakdown->moduleTerm[static_cast<std::size_t>(k)][0] -= perParameter;
    }
    breakdown->rootTerm += perParameter * (core.hierLevelSize(topLevel) - 1);
  }
  return m_multiplier * static_cast<double>(freeParameters) / (2.0 * m_totalDegree * std::log(2.0));
}

// ===================================================
// PreferredModulesCorrection (--preferred-number-of-modules: |K - K_pref| bias)
// ===================================================

double PreferredModulesCorrection::hierarchicalCorrection(const ColumnarStackView& core, StackBreakdown* breakdown) const
{
  // The TOP modules, the root's children -- the object-oriented engine's K
  // (calcTreeCodelengthCost(root.childDegree()), #1068). On a two-level stack that
  // is the leaf-module level. <2 levels means no modules; the base handles that
  // and the one-level fallback would collapse it anyway.
  if (core.hierNumLevels() < 2)
    return 0.0;
  const double penalty = cost(core.hierLevelSize(static_cast<int>(core.hierNumLevels()) - 1));
  // |K - K_pref| is one global scalar about the partition as a whole, not a sum
  // over modules — there is nothing to split, and splitting it evenly would invent
  // a per-module structure the penalty does not have. Convention: charge it to the
  // root, whose index codebook names the modules it counts.
  if (breakdown != nullptr)
    breakdown->rootTerm += penalty;
  return penalty;
}

double PreferredModulesCorrection::initMoveLoop(const std::vector<int>& leafModule, int numModules)
{
  m_moduleMembers.assign(numModules, 0);
  for (int m : leafModule)
    ++m_moduleMembers[m];
  m_numNonEmpty = 0;
  for (int c : m_moduleMembers)
    if (c > 0)
      ++m_numNonEmpty;
  return cost(m_numNonEmpty);
}

double PreferredModulesCorrection::moveDelta(int /*leaf*/, int oldMod, int newMod, VisitCache& /*visit*/) const
{
  if (oldMod == newMod)
    return 0.0;
  // K changes only when the move empties the old module or fills an empty new
  // one (exactly BiasedMapEquation::getDeltaNumModulesIfMoving).
  const int deltaK = (m_moduleMembers[oldMod] == 1 ? -1 : 0) + (m_moduleMembers[newMod] == 0 ? 1 : 0);
  if (deltaK == 0)
    return 0.0;
  return cost(m_numNonEmpty + deltaK) - cost(m_numNonEmpty);
}

void PreferredModulesCorrection::applyMove(int /*leaf*/, int oldMod, int newMod)
{
  if (oldMod == newMod)
    return;
  if (m_moduleMembers[newMod] == 0)
    ++m_numNonEmpty;
  ++m_moduleMembers[newMod];
  --m_moduleMembers[oldMod];
  if (m_moduleMembers[oldMod] == 0)
    --m_numNonEmpty;
}

double PreferredModulesCorrection::mergeDelta(int a, int b) const
{
  // Folding module A into B drops K by one only when both are non-empty.
  const int deltaK = (m_moduleMembers[a] > 0 && m_moduleMembers[b] > 0) ? -1 : 0;
  if (deltaK == 0)
    return 0.0;
  return cost(m_numNonEmpty + deltaK) - cost(m_numNonEmpty);
}

void PreferredModulesCorrection::applyMerge(int a, int b)
{
  if (m_moduleMembers[a] == 0)
    return;
  if (m_moduleMembers[b] == 0) {
    // Non-empty A into empty B: B gains A's members as A empties — K unchanged.
    m_moduleMembers[b] = m_moduleMembers[a];
  } else {
    m_moduleMembers[b] += m_moduleMembers[a];
    --m_numNonEmpty;
  }
  m_moduleMembers[a] = 0;
}

double MetaCorrection::hierarchicalCorrection(const ColumnarStackView& core, StackBreakdown* breakdown) const
{
  using infomath::plogp;
  // Meta term applies at the leaf-module level (level 1): for each bottom
  // module, metaDataRate * F_m * (-sum_c plogp(f_c / F_m)) == metaDataRate *
  // (plogp(F_m) - sum_c plogp(f_c)), matching MetaCollection::calculateEntropy
  // summed over leaf modules.
  if (core.hierNumLevels() < 2)
    return 0.0;
  const int nLeaves = core.numLeaves();
  const int numModules = core.hierLevelSize(1);

  std::vector<double> moduleFlow(numModules, 0.0);
  std::unordered_map<long long, double> catFlow; // key = (module<<32)|category
  for (int i = 0; i < nLeaves; ++i) {
    const int m = core.hierLeafModule(i);
    moduleFlow[m] += m_leafWeight[i];
    const long long key = (static_cast<long long>(m) << 32) | static_cast<unsigned int>(m_leafCategory[i]);
    catFlow[key] += m_leafWeight[i];
  }

  double total = 0.0;
  for (int m = 0; m < numModules; ++m)
    total += plogp(moduleFlow[m]);
  for (const auto& kv : catFlow)
    total -= plogp(kv.second);
  // Per-node split: the meta term is a sum over leaf modules, so it charges the
  // level-1 modules. Summed separately from `total` (whose two-loop order is part
  // of the reported number and stays untouched), so the two can differ in the last
  // ulp; that is reporting noise, not a second objective.
  if (breakdown != nullptr) {
    for (int m = 0; m < numModules; ++m)
      breakdown->moduleTerm[1][static_cast<std::size_t>(m)] += m_metaDataRate * plogp(moduleFlow[m]);
    for (const auto& kv : catFlow)
      breakdown->moduleTerm[1][static_cast<std::size_t>(kv.first >> 32)] -= m_metaDataRate * plogp(kv.second);
  }
  return m_metaDataRate * total;
}

double MetaCorrection::moduleCategoryFlow(int module, int category) const
{
  const auto& cats = m_moduleCatFlow[module];
  const auto it = cats.find(category);
  return it == cats.end() ? 0.0 : it->second;
}

void MetaCorrection::setUnits(const std::vector<int>& leafToUnit, int numUnits)
{
  // Per-unit sparse (category -> weight) aggregates + total weight, ascending
  // category id for deterministic iteration.
  std::vector<std::unordered_map<int, double>> agg(numUnits);
  m_unitWeight.assign(numUnits, 0.0);
  const int nLeaves = static_cast<int>(leafToUnit.size());
  for (int i = 0; i < nLeaves; ++i) {
    agg[leafToUnit[i]][m_leafCategory[i]] += m_leafWeight[i];
    m_unitWeight[leafToUnit[i]] += m_leafWeight[i];
  }
  m_unitCats.assign(numUnits, {});
  for (int u = 0; u < numUnits; ++u) {
    m_unitCats[u].assign(agg[u].begin(), agg[u].end());
    std::sort(m_unitCats[u].begin(), m_unitCats[u].end());
  }
}

void MetaCorrection::resetUnitsToLeaves()
{
  m_unitCats.clear();
  m_unitWeight.clear();
}

double MetaCorrection::initMoveLoop(const std::vector<int>& unitModule, int numModules)
{
  using infomath::plogp;
  m_moduleFlow.assign(numModules, 0.0);
  m_moduleCatFlow.assign(numModules, {});
  const int nUnits = static_cast<int>(unitModule.size());
  if (m_unitCats.empty()) {
    // Units are leaves.
    for (int i = 0; i < nUnits; ++i) {
      const int m = unitModule[i];
      m_moduleFlow[m] += m_leafWeight[i];
      m_moduleCatFlow[m][m_leafCategory[i]] += m_leafWeight[i];
    }
  } else {
    for (int u = 0; u < nUnits; ++u) {
      const int m = unitModule[u];
      m_moduleFlow[m] += m_unitWeight[u];
      for (const auto& cw : m_unitCats[u])
        m_moduleCatFlow[m][cw.first] += cw.second;
    }
  }
  double total = 0.0;
  for (int m = 0; m < numModules; ++m)
    total += plogp(m_moduleFlow[m]);
  for (const auto& cats : m_moduleCatFlow)
    for (const auto& kv : cats)
      total -= plogp(kv.second);
  return m_metaDataRate * total;
}

double MetaCorrection::moveDelta(int unit, int oldMod, int newMod, VisitCache& visit) const
{
  using infomath::plogp;
  if (oldMod == newMod)
    return 0.0;
  // term(m) = plogp(F_m) - sum_c plogp(f_c). Only F and the unit's categories
  // change in the two modules.
  const double Fo = m_moduleFlow[oldMod], Fn = m_moduleFlow[newMod];
  if (m_unitCats.empty()) {
    const int q = m_leafCategory[unit];
    const double w = m_leafWeight[unit];
    // The old-module delta is identical for every candidate the move loop probes
    // for the same leaf, so it (and plogp(w)) is computed once and cached; a
    // candidate module lacking category q (the common case) needs no category
    // logs — plogp(0) == 0 and plogp(0 + w) == plogp(w), cached alongside.
    if (!visit.filled) {
      const double fo = moduleCategoryFlow(oldMod, q);
      visit.oldTerm = (plogp(Fo - w) - plogp(Fo)) - (plogp(fo - w) - plogp(fo));
      visit.unitTerm = plogp(w);
      visit.filled = true;
    }
    const double fn = moduleCategoryFlow(newMod, q);
    const double dNew = (plogp(Fn + w) - plogp(Fn))
        - (fn == 0.0 ? visit.unitTerm : (plogp(fn + w) - plogp(fn)));
    return m_metaDataRate * (visit.oldTerm + dNew);
  }
  const double w = m_unitWeight[unit];
  double d = (plogp(Fo - w) - plogp(Fo)) + (plogp(Fn + w) - plogp(Fn));
  for (const auto& cw : m_unitCats[unit]) {
    const double fo = moduleCategoryFlow(oldMod, cw.first), fn = moduleCategoryFlow(newMod, cw.first);
    d -= (plogp(fo - cw.second) - plogp(fo)) + (plogp(fn + cw.second) - plogp(fn));
  }
  return m_metaDataRate * d;
}

void MetaCorrection::applyMove(int unit, int oldMod, int newMod)
{
  if (oldMod == newMod)
    return;
  auto moveWeight = [&](int q, double w) {
    auto& oldCats = m_moduleCatFlow[oldMod];
    auto oit = oldCats.find(q);
    if (oit != oldCats.end()) {
      oit->second -= w;
      if (oit->second <= 1e-16)
        oldCats.erase(oit);
    }
    m_moduleCatFlow[newMod][q] += w;
  };
  if (m_unitCats.empty()) {
    const double w = m_leafWeight[unit];
    m_moduleFlow[oldMod] -= w;
    m_moduleFlow[newMod] += w;
    moveWeight(m_leafCategory[unit], w);
    return;
  }
  const double w = m_unitWeight[unit];
  m_moduleFlow[oldMod] -= w;
  m_moduleFlow[newMod] += w;
  for (const auto& cw : m_unitCats[unit])
    moveWeight(cw.first, cw.second);
}

double MetaCorrection::mergeDelta(int a, int b) const
{
  using infomath::plogp;
  // contribution(m) = metaDataRate * (plogp(F_m) - sum_c plogp(f_{m,c})).
  const double Fa = m_moduleFlow[a], Fb = m_moduleFlow[b];
  double d = plogp(Fa + Fb) - plogp(Fa) - plogp(Fb); // change in the F term
  const auto& ca = m_moduleCatFlow[a];
  const auto& cb = m_moduleCatFlow[b];
  for (const auto& kv : ca) {
    const auto it = cb.find(kv.first);
    if (it == cb.end())
      continue; // category only in A: plogp(a+0) - plogp(a) - plogp(0) == 0
    const double bv = it->second;
    d -= plogp(kv.second + bv) - plogp(kv.second) - plogp(bv); // -sum_c plogp(f_c)
  }
  return m_metaDataRate * d;
}

double MetaCorrection::mergeDeltaLowerBound(int a, int b) const
{
  // The entropy of the categories of two modules together is at least what it is apart.
  return -m_metaDataRate * kBoundRounding * (1.0 + m_moduleFlow[a] + m_moduleFlow[b]);
}

void MetaCorrection::applyMerge(int a, int b)
{
  m_moduleFlow[b] += m_moduleFlow[a];
  m_moduleFlow[a] = 0.0;
  auto& ca = m_moduleCatFlow[a];
  auto& cb = m_moduleCatFlow[b];
  for (const auto& kv : ca)
    cb[kv.first] += kv.second;
  ca.clear();
}

std::unique_ptr<ColumnarCorrection> MetaCorrection::sliceForLeaves(const std::vector<int>& globalLeafIds) const
{
  const int n = static_cast<int>(globalLeafIds.size());
  std::vector<int> category(n);
  std::vector<double> weight(n);
  for (int j = 0; j < n; ++j) {
    const int g = globalLeafIds[j];
    category[j] = m_leafCategory[g];
    weight[j] = m_leafWeight[g];
  }
  return std::make_unique<MetaCorrection>(std::move(category), std::move(weight), m_metaDataRate);
}

// ===================================================
// MemCorrection (memory / state networks: physical-node codebook)
// ===================================================

MemCorrection::MemCorrection(std::vector<int> leafPhysical, std::vector<double> leafFlow)
    : m_leafPhysical(std::move(leafPhysical)), m_leafFlow(std::move(leafFlow)), m_cState(0.0)
{
  using infomath::plogp;
  for (double f : m_leafFlow)
    m_cState += plogp(f);
  // Compact the physical ids to [0, P): every downstream structure (module
  // maps, reverse index) keys on the compact id, and the dense per-module
  // lookup (see initMoveLoop) indexes with it directly.
  std::unordered_map<int, int> compact;
  compact.reserve(m_leafPhysical.size());
  for (auto& p : m_leafPhysical) {
    const auto r = compact.emplace(p, static_cast<int>(compact.size()));
    p = r.first->second;
  }
  m_numPhys = static_cast<int>(compact.size());
  m_physStart.assign(static_cast<std::size_t>(m_numPhys) + 1, 0);
  for (int p : m_leafPhysical)
    ++m_physStart[static_cast<std::size_t>(p) + 1];
  for (int p = 0; p < m_numPhys; ++p)
    m_physStart[p + 1] += m_physStart[p];
  m_physLeaves.resize(m_leafPhysical.size());
  std::vector<int> next(m_physStart.begin(), m_physStart.end() - 1);
  for (std::size_t i = 0; i < m_leafPhysical.size(); ++i)
    m_physLeaves[static_cast<std::size_t>(next[m_leafPhysical[i]]++)] = static_cast<int>(i);
  std::vector<int> counts(static_cast<std::size_t>(m_numPhys));
  for (int p = 0; p < m_numPhys; ++p)
    counts[p] = m_physStart[p + 1] - m_physStart[p];
  m_leafTableStart = tableStarts(counts);
}

std::vector<std::size_t> MemCorrection::tableStarts(const std::vector<int>& counts)
{
  std::vector<std::size_t> starts(counts.size() + 1, 0);
  for (std::size_t p = 0; p < counts.size(); ++p) {
    std::size_t capacity = 2;
    while (capacity < 2 * static_cast<std::size_t>(counts[p]))
      capacity *= 2;
    starts[p + 1] = starts[p] + capacity;
  }
  return starts;
}

namespace {
  // Home slot of a module id before masking: the high half of a Fibonacci product.
  inline std::size_t physSlotHome(int module)
  {
    return static_cast<std::size_t>((static_cast<std::uint64_t>(static_cast<std::uint32_t>(module)) * 0x9E3779B97F4A7C15ULL) >> 32);
  }
} // namespace

double MemCorrection::physFlow(int module, int physical) const
{
  if (m_dense)
    return m_densePhysFlow[static_cast<std::size_t>(module) * m_numPhys + physical];
  const PhysSlot* table = m_physTable.data() + m_physTableStart[static_cast<std::size_t>(physical)];
  const std::size_t mask = m_physTableStart[static_cast<std::size_t>(physical) + 1] - m_physTableStart[static_cast<std::size_t>(physical)] - 1;
  for (std::size_t i = physSlotHome(module) & mask;; i = (i + 1) & mask) {
    if (table[i].module == module)
      return table[i].flow;
    if (table[i].module < 0)
      return 0.0;
  }
}

MemCorrection::PhysSlot* MemCorrection::physSlot(int module, int physical, bool insert)
{
  PhysSlot* table = m_physTable.data() + m_physTableStart[static_cast<std::size_t>(physical)];
  const std::size_t mask = m_physTableStart[static_cast<std::size_t>(physical) + 1] - m_physTableStart[static_cast<std::size_t>(physical)] - 1;
  for (std::size_t i = physSlotHome(module) & mask;; i = (i + 1) & mask) {
    if (table[i].module == module)
      return table + i;
    if (table[i].module < 0) {
      if (!insert)
        return nullptr;
      table[i] = PhysSlot { module, 0, 0.0 };
      return table + i;
    }
  }
}

void MemCorrection::physSlotErase(int physical, PhysSlot* slot)
{
  // Remove the entry and close the gap (backward shift), so every later probe
  // still ends at an empty slot.
  PhysSlot* table = m_physTable.data() + m_physTableStart[static_cast<std::size_t>(physical)];
  const std::size_t mask = m_physTableStart[static_cast<std::size_t>(physical) + 1] - m_physTableStart[static_cast<std::size_t>(physical)] - 1;
  std::size_t hole = static_cast<std::size_t>(slot - table);
  for (std::size_t j = (hole + 1) & mask; table[j].module >= 0; j = (j + 1) & mask) {
    const std::size_t home = physSlotHome(table[j].module) & mask;
    // Entry j moves back into the hole unless its home lies cyclically in (hole, j].
    const bool homeBetween = hole <= j ? (home > hole && home <= j) : (home > hole || home <= j);
    if (!homeBetween) {
      table[hole] = table[j];
      hole = j;
    }
  }
  table[hole].module = -1;
}

double MemCorrection::hierarchicalCorrection(const ColumnarStackView& core, StackBreakdown* breakdown) const
{
  using infomath::plogp;
  if (core.hierNumLevels() < 2)
    return 0.0;
  const int numModules = core.hierLevelSize(1);
  // Every base objective charges F_m at exactly 1 (see the class comment), so the
  // substitution telescopes and the per-module split is needed only to report one.
  const bool perModule = breakdown != nullptr;
  std::vector<double> fState, fPhys;
  if (perModule) {
    fState.assign(static_cast<std::size_t>(numModules), 0.0);
    fPhys.assign(static_cast<std::size_t>(numModules), 0.0);
    for (int i = 0; i < core.numLeaves(); ++i)
      fState[static_cast<std::size_t>(core.hierLeafModule(i))] += plogp(m_leafFlow[i]);
  }
  // F^phys: per physical node, its flow in each module that holds one of its
  // leaves, summed in a dense per-module scratch (zero between calls). A
  // zero-flow leaf can list its module twice; the second visit adds plogp(0) = 0.
  if (static_cast<int>(m_moduleScratch.size()) < numModules)
    m_moduleScratch.resize(static_cast<std::size_t>(numModules), 0.0);
  double physSum = 0.0;
  for (int p = 0; p < m_numPhys; ++p) {
    for (int j = m_physStart[p]; j < m_physStart[p + 1]; ++j) {
      const int i = m_physLeaves[j];
      double& f = m_moduleScratch[static_cast<std::size_t>(core.hierLeafModule(i))];
      if (f == 0.0)
        m_touched.push_back(core.hierLeafModule(i));
      f += m_leafFlow[i];
    }
    for (int m : m_touched) {
      double& f = m_moduleScratch[static_cast<std::size_t>(m)];
      const double term = plogp(f);
      physSum += term;
      if (perModule)
        fPhys[static_cast<std::size_t>(m)] += term;
      f = 0.0;
    }
    m_touched.clear();
  }
  // sum_m (F_m^state - F_m^phys) telescopes into the two global sums. The split is
  // still what a breakdown reports: the physical codebook substitution happens per
  // leaf module.
  if (breakdown != nullptr)
    for (int m = 0; m < numModules; ++m)
      breakdown->moduleTerm[1][static_cast<std::size_t>(m)] += fState[static_cast<std::size_t>(m)] - fPhys[static_cast<std::size_t>(m)];
  return m_cState - physSum;
}

void MemCorrection::setUnits(const std::vector<int>& leafToUnit, int numUnits)
{
  // Per-unit sparse (physical -> flow) aggregates. The physical nodes come in
  // ascending order, so each unit's do too, and the entry to add to is its last.
  m_unitPhys.assign(static_cast<std::size_t>(numUnits), {});
  std::vector<int> counts(static_cast<std::size_t>(m_numPhys), 0); // units that hold each node
  for (int p = 0; p < m_numPhys; ++p)
    for (int j = m_physStart[p]; j < m_physStart[p + 1]; ++j) {
      const int leaf = m_physLeaves[j];
      auto& phys = m_unitPhys[static_cast<std::size_t>(leafToUnit[static_cast<std::size_t>(leaf)])];
      if (phys.empty() || phys.back().physical != p) {
        phys.push_back({ p, 0.0, 0.0 });
        ++counts[p];
      }
      phys.back().flow += m_leafFlow[leaf];
    }
  for (auto& phys : m_unitPhys)
    for (UnitPhys& pf : phys)
      pf.flowLogFlow = infomath::plogp(pf.flow);
  m_unitTableStart = tableStarts(counts);
}

void MemCorrection::resetUnitsToLeaves()
{
  m_unitPhys.clear();
}

double MemCorrection::initMoveLoop(const std::vector<int>& unitModule, int numModules)
{
  using infomath::plogp;
  // physFlow is the move loop's hot read. When the module x physical table fits
  // comfortably in memory it is a dense array (state networks typically have far fewer
  // physical nodes than state nodes), otherwise one small table per physical node (see
  // m_physTable). Aggregated units always use the tables, for moveDeltas to walk.
  m_dense = m_unitPhys.empty() && static_cast<double>(numModules) * static_cast<double>(m_numPhys) <= kDenseLookupLimit;
  m_physTableStart = m_unitPhys.empty() ? m_leafTableStart : m_unitTableStart;
  if (m_dense)
    m_densePhysFlow.assign(static_cast<std::size_t>(numModules) * m_numPhys, 0.0);
  else
    m_physTable.assign(m_physTableStart.back(), PhysSlot { -1, 0, 0.0 });
  m_physMain.clear();
  m_modulePhysFlow.clear();

  // The entries with flow, each listed once: when its first flow comes in.
  std::vector<const double*> entries;
  const auto place = [&](int m, int p, double f) {
    double* flow;
    if (m_dense) {
      flow = &m_densePhysFlow[static_cast<std::size_t>(m) * m_numPhys + p];
    } else {
      PhysSlot* slot = physSlot(m, p, true);
      ++slot->units;
      flow = &slot->flow;
    }
    if (*flow == 0.0 && f != 0.0)
      entries.push_back(flow);
    *flow += f;
  };
  const int nUnits = static_cast<int>(unitModule.size());
  if (m_unitPhys.empty()) {
    entries.reserve(static_cast<std::size_t>(nUnits));
    for (int i = 0; i < nUnits; ++i)
      place(unitModule[i], m_leafPhysical[i], m_leafFlow[i]);
  } else {
    for (int u = 0; u < nUnits; ++u)
      for (const auto& pf : m_unitPhys[u])
        place(unitModule[u], pf.physical, pf.flow);
  }
  double sum = 0.0;
  for (const double* flow : entries)
    sum += plogp(*flow);
  return m_cState - sum;
}

void MemCorrection::prepareMerges(const std::vector<int>& leafModule, int numModules)
{
  m_modulePhysFlow.assign(static_cast<std::size_t>(numModules), {});
  m_mergeFlow.assign(static_cast<std::size_t>(numModules), 0.0);
  for (int p = 0; p < m_numPhys; ++p)
    for (int j = m_physStart[p]; j < m_physStart[p + 1]; ++j) {
      const int leaf = m_physLeaves[j];
      const double f = m_leafFlow[leaf];
      if (f == 0.0)
        continue;
      const std::size_t m = static_cast<std::size_t>(leafModule[static_cast<std::size_t>(leaf)]);
      auto& phys = m_modulePhysFlow[m];
      if (phys.empty() || phys.back().first != p)
        phys.emplace_back(p, 0.0);
      phys.back().second += f;
      m_mergeFlow[m] += f;
    }
  m_mergeFlowLogFlow.resize(m_mergeFlow.size());
  for (std::size_t m = 0; m < m_mergeFlow.size(); ++m)
    m_mergeFlowLogFlow[m] = infomath::plogp(m_mergeFlow[m]);
}

double MemCorrection::moveDelta(int unit, int oldMod, int newMod, VisitCache& visit) const
{
  using infomath::plogp;
  if (oldMod == newMod)
    return 0.0;
  // term = C_state - sum plogp(physFlow); only the unit's physicals in the two
  // modules change. The old-module part is identical for every candidate of the
  // same unit, so it is computed once and cached (the move loop probes many
  // candidates per unit); a candidate without the unit's physical (the common
  // case) needs no logs at all: plogp(0) == 0 and plogp(0 + f) == plogp(f),
  // which is cached alongside.
  if (m_unitPhys.empty()) {
    const int p = m_leafPhysical[unit];
    const double f = m_leafFlow[unit];
    if (!visit.filled) {
      const double oc = physFlow(oldMod, p);
      visit.oldTerm = plogp(oc) - plogp(oc - f);
      visit.unitTerm = plogp(f);
      visit.filled = true;
    }
    const double nc = physFlow(newMod, p);
    return visit.oldTerm + (nc == 0.0 ? -visit.unitTerm : (plogp(nc) - plogp(nc + f)));
  }
  double d = 0.0;
  for (const auto& pf : m_unitPhys[unit]) {
    const double oc = physFlow(oldMod, pf.physical), nc = physFlow(newMod, pf.physical);
    const double dOld = (oc == 0.0) ? 0.0 : (plogp(oc) - plogp(oc - pf.flow));
    const double dNew = (nc == 0.0) ? -pf.flowLogFlow : (plogp(nc) - plogp(nc + pf.flow));
    d += dOld + dNew;
  }
  return d;
}

void MemCorrection::moveDeltas(int unit, int oldMod, const MoveCandidates& candidates, const std::vector<int>& unitModule, VisitCache& visit, double* deltas) const
{
  using infomath::plogp;
  const std::size_t numCandidates = candidates.list.size();
  if (!m_unitPhys.empty()) {
    // As if no candidate held any of the unit's physical nodes, then, per node, what the
    // candidates that do hold it gain by sharing it.
    double unshared = 0.0;
    for (const UnitPhys& pf : m_unitPhys[unit]) {
      const double oc = physFlow(oldMod, pf.physical);
      unshared += (oc == 0.0 ? 0.0 : plogp(oc) - plogp(oc - pf.flow)) - pf.flowLogFlow;
    }
    std::fill(deltas, deltas + numCandidates, unshared);
    for (const UnitPhys& pf : m_unitPhys[unit]) {
      if (pf.flow == 0.0)
        continue;
      const auto share = [&](std::size_t place, double nc) {
        deltas[place] += plogp(nc) - plogp(nc + pf.flow) + pf.flowLogFlow;
      };
      const PhysSlot* const first = m_physTable.data() + m_physTableStart[static_cast<std::size_t>(pf.physical)];
      const PhysSlot* const last = m_physTable.data() + m_physTableStart[static_cast<std::size_t>(pf.physical) + 1];
      // Reading a slot in turn is cheaper than a probe.
      if (static_cast<std::size_t>(last - first) <= 4 * numCandidates) {
        for (const PhysSlot* entry = first; entry != last; ++entry) {
          if (entry->module < 0 || entry->flow == 0.0 || entry->module == oldMod)
            continue;
          const int place = candidates.slot[static_cast<std::size_t>(entry->module)];
          if (place != 0)
            share(static_cast<std::size_t>(place) - 1, entry->flow);
        }
      } else {
        for (std::size_t i = 0; i < numCandidates; ++i) {
          const int m = candidates.list[i].module;
          const double nc = m == oldMod ? 0.0 : physFlow(m, pf.physical);
          if (nc != 0.0)
            share(i, nc);
        }
      }
    }
    return;
  }

  // Most candidates hold none of the leaf's physical node. When the node has fewer states
  // than there are candidates, find those that do from the states.
  const int p = m_leafPhysical[unit];
  if (static_cast<std::size_t>(m_physStart[p + 1] - m_physStart[p]) > numCandidates) {
    for (std::size_t i = 0; i < numCandidates; ++i)
      deltas[i] = moveDelta(unit, oldMod, candidates.list[i].module, visit);
    return;
  }
  const double f = m_leafFlow[unit];
  const double oc = physFlow(oldMod, p);
  visit.oldTerm = plogp(oc) - plogp(oc - f);
  visit.unitTerm = plogp(f);
  visit.filled = true;
  std::fill(deltas, deltas + numCandidates, visit.oldTerm + -visit.unitTerm);
  for (int j = m_physStart[p]; j < m_physStart[p + 1]; ++j) {
    const int m = unitModule[static_cast<std::size_t>(m_physLeaves[static_cast<std::size_t>(j)])];
    const int place = candidates.slot[static_cast<std::size_t>(m)];
    if (place == 0 || m == oldMod)
      continue;
    const double nc = physFlow(m, p);
    if (nc != 0.0)
      deltas[place - 1] = visit.oldTerm + (plogp(nc) - plogp(nc + f));
  }
}

void MemCorrection::prefetchMoveDeltas(int unit) const
{
  if (!m_unitPhys.empty() || m_dense)
    return;
  const std::size_t p = static_cast<std::size_t>(m_leafPhysical[unit]);
  const std::size_t first = m_physTableStart[p], last = std::min(m_physTableStart[p + 1], first + 32);
  for (std::size_t i = first; i < last; i += 64 / sizeof(PhysSlot))
    INFOMAP_PREFETCH(&m_physTable[i]);
}

void MemCorrection::applyMove(int unit, int oldMod, int newMod)
{
  if (oldMod == newMod)
    return;
  auto moveFlow = [&](int p, double f) {
    double grown;
    if (m_dense) {
      auto& ov = m_densePhysFlow[static_cast<std::size_t>(oldMod) * m_numPhys + p];
      ov -= f;
      if (ov <= 1e-16)
        ov = 0.0; // keep the zero fast path exact
      grown = m_densePhysFlow[static_cast<std::size_t>(newMod) * m_numPhys + p] += f;
    } else {
      // The entry is missing only for a zero-flow unit that a merge carried over
      // (applyMerge walks the per-module map, which drops zero flows): nothing to
      // subtract then.
      if (PhysSlot* from = physSlot(oldMod, p, false)) {
        from->flow -= f;
        if (from->flow <= 1e-16)
          from->flow = 0.0; // as the dense form: keep the zero fast path exact
        if (--from->units <= 0)
          physSlotErase(p, from);
      }
      PhysSlot* to = physSlot(newMod, p, true);
      grown = to->flow += f;
      ++to->units;
    }
    if (!m_physMain.empty()) {
      if (m_physMain[static_cast<std::size_t>(p)] == oldMod)
        m_physMain[static_cast<std::size_t>(p)] = kStaleMain;
      else
        noteGrown(newMod, p, grown);
    }
  };
  if (m_unitPhys.empty()) {
    moveFlow(m_leafPhysical[unit], m_leafFlow[unit]);
    return;
  }
  for (const auto& pf : m_unitPhys[unit])
    moveFlow(pf.physical, pf.flow);
}

void MemCorrection::noteGrown(int module, int physical, double flow)
{
  int& main = m_physMain[static_cast<std::size_t>(physical)];
  if (main == module || main == kStaleMain || flow <= 0.0)
    return;
  const double mainFlow = main == kNoMain ? 0.0 : physFlow(main, physical);
  if (flow > mainFlow || (flow == mainFlow && module < main))
    main = module;
}

void MemCorrection::prepareMoveTargets(int leaf, const std::vector<int>& leafModule)
{
  const int p = m_leafPhysical[leaf];
  if (m_physMain.empty())
    m_physMain.assign(static_cast<std::size_t>(m_numPhys), kStaleMain);
  int& main = m_physMain[static_cast<std::size_t>(p)];
  if (main == kStaleMain) {
    main = kNoMain;
    double mainFlow = 0.0;
    for (int j = m_physStart[p]; j < m_physStart[p + 1]; ++j) {
      const int m = leafModule[static_cast<std::size_t>(m_physLeaves[static_cast<std::size_t>(j)])];
      const double flow = physFlow(m, p);
      if (flow > mainFlow || (flow == mainFlow && flow > 0.0 && m < main)) {
        mainFlow = flow;
        main = m;
      }
    }
  }
}

void MemCorrection::proposeMoveTargets(int leaf, std::vector<int>& out) const
{
  const int main = m_physMain[static_cast<std::size_t>(m_leafPhysical[leaf])];
  if (main != kNoMain)
    out.push_back(main);
}

double MemCorrection::mergeDelta(int a, int b) const
{
  using infomath::plogp;
  // contribution(m) = -sum_p plogp(physFlow_m[p]); merging folds A's physical
  // flows into B. Only physicals present in BOTH modules change the sum (a
  // physical in only one keeps its single plogp term). Iterate the (smaller)
  // A side; b-only physicals are handled when B is the A of another pair.
  const auto& pa = m_modulePhysFlow[a];
  double dSum = 0.0; // change in sum_p plogp(physFlow)
  for (const auto& kv : pa) {
    const double bv = physFlow(b, kv.first);
    if (bv == 0.0)
      continue; // physical only in A: plogp(a+0) - plogp(a) - plogp(0) == 0
    dSum += plogp(kv.second + bv) - plogp(kv.second) - plogp(bv);
  }
  return -dSum; // correction = C_state - sum_p plogp; delta correction = -dSum
}

double MemCorrection::mergeDeltaLowerBound(int a, int b) const
{
  // Merging gains, per physical node, plogp(x + y) - plogp(x) - plogp(y) for its flows x and
  // y in the two modules. By the log-sum inequality these add up to at most the same
  // expression in the modules' flows, as if both held one and the same physical node.
  const double gain = infomath::plogp(m_mergeFlow[a] + m_mergeFlow[b]) - m_mergeFlowLogFlow[a] - m_mergeFlowLogFlow[b];
  return -gain - kBoundRounding;
}

void MemCorrection::applyMerge(int a, int b)
{
  auto& pa = m_modulePhysFlow[a];
  auto& pb = m_modulePhysFlow[b];
  for (const auto& kv : pa) {
    if (m_dense) {
      m_densePhysFlow[static_cast<std::size_t>(b) * m_numPhys + kv.first] += kv.second;
      m_densePhysFlow[static_cast<std::size_t>(a) * m_numPhys + kv.first] = 0.0;
    } else {
      int units = 0;
      if (PhysSlot* from = physSlot(a, kv.first, false)) {
        units = from->units;
        physSlotErase(kv.first, from);
      }
      PhysSlot* to = physSlot(b, kv.first, true);
      to->flow += kv.second;
      to->units += units;
    }
  }
  std::vector<std::pair<int, double>> merged;
  merged.reserve(pa.size() + pb.size());
  auto ia = pa.begin(), ib = pb.begin();
  while (ia != pa.end() && ib != pb.end()) {
    if (ia->first < ib->first) {
      merged.push_back(*ia++);
    } else if (ib->first < ia->first) {
      merged.push_back(*ib++);
    } else {
      merged.emplace_back(ib->first, ib->second + ia->second);
      ++ia;
      ++ib;
    }
  }
  merged.insert(merged.end(), ia, pa.end());
  merged.insert(merged.end(), ib, pb.end());
  pb = std::move(merged);
  std::vector<std::pair<int, double>>().swap(pa);
  m_mergeFlow[b] += m_mergeFlow[a];
  m_mergeFlowLogFlow[b] = infomath::plogp(m_mergeFlow[b]);
  m_mergeFlow[a] = m_mergeFlowLogFlow[a] = 0.0;
}

std::unique_ptr<ColumnarCorrection> MemCorrection::sliceForLeaves(const std::vector<int>& globalLeafIds) const
{
  const int n = static_cast<int>(globalLeafIds.size());
  std::vector<int> physical(n);
  std::vector<double> flow(n);
  for (int j = 0; j < n; ++j) {
    const int g = globalLeafIds[j];
    physical[j] = m_leafPhysical[g];
    flow[j] = m_leafFlow[g];
  }
  return std::make_unique<MemCorrection>(std::move(physical), std::move(flow));
}

// ===================================================
// LossyCorrection (rate-distortion map equation: noise modules)
// ===================================================

LossyCorrection::LossyCorrection(std::vector<double> leafFlow, std::vector<double> leafEntropy, double lambda)
    : m_leafFlow(std::move(leafFlow)), m_leafEntropy(std::move(leafEntropy)), m_lambda(lambda)
{
  using infomath::plogp;
  m_leafFlf.resize(m_leafFlow.size());
  for (std::size_t i = 0; i < m_leafFlow.size(); ++i)
    m_leafFlf[i] = plogp(m_leafFlow[i]);
}

double LossyCorrection::moduleCost(double flow, double flowLogFlow, double entropy) const
{
  using infomath::plogp;
  // Naming-overhead loss beyond the tolerated distortion; 0 when the module is
  // not noise (matches LossyMapEquation::calcCorrection).
  return std::max(0.0, (plogp(flow) - flowLogFlow) - m_lambda * entropy);
}

double LossyCorrection::hierarchicalCorrection(const ColumnarStackView& core, StackBreakdown* breakdown) const
{
  if (core.hierNumLevels() < 2)
    return 0.0;
  const int nLeaves = core.numLeaves();
  const int numModules = core.hierLevelSize(1);
  std::vector<double> F(numModules, 0.0), flf(numModules, 0.0), H(numModules, 0.0);
  for (int i = 0; i < nLeaves; ++i) {
    const int m = core.hierLeafModule(i);
    F[m] += m_leafFlow[i];
    flf[m] += m_leafFlf[i];
    H[m] += m_leafEntropy[i];
  }
  double sumC = 0.0;
  for (int m = 0; m < numModules; ++m) {
    const double c = moduleCost(F[m], flf[m], H[m]);
    sumC += c;
    // The noise-module discount is already per leaf module; charge it there.
    if (breakdown != nullptr)
      breakdown->moduleTerm[1][static_cast<std::size_t>(m)] -= c;
  }
  return -sumC; // objective J = base - sum_m c_m
}

double LossyCorrection::initMoveLoop(const std::vector<int>& leafModule, int numModules)
{
  m_moduleFlow.assign(numModules, 0.0);
  m_moduleFlf.assign(numModules, 0.0);
  m_moduleEntropy.assign(numModules, 0.0);
  const int nLeaves = static_cast<int>(leafModule.size());
  for (int i = 0; i < nLeaves; ++i) {
    const int m = leafModule[i];
    m_moduleFlow[m] += m_leafFlow[i];
    m_moduleFlf[m] += m_leafFlf[i];
    m_moduleEntropy[m] += m_leafEntropy[i];
  }
  double sumC = 0.0;
  for (int m = 0; m < numModules; ++m)
    sumC += moduleCost(m_moduleFlow[m], m_moduleFlf[m], m_moduleEntropy[m]);
  return -sumC;
}

double LossyCorrection::moveDelta(int leaf, int oldMod, int newMod, VisitCache& /*visit*/) const
{
  if (oldMod == newMod)
    return 0.0;
  const double f = m_leafFlow[leaf], lf = m_leafFlf[leaf], h = m_leafEntropy[leaf];
  const double dOld = moduleCost(m_moduleFlow[oldMod] - f, m_moduleFlf[oldMod] - lf, m_moduleEntropy[oldMod] - h)
      - moduleCost(m_moduleFlow[oldMod], m_moduleFlf[oldMod], m_moduleEntropy[oldMod]);
  const double dNew = moduleCost(m_moduleFlow[newMod] + f, m_moduleFlf[newMod] + lf, m_moduleEntropy[newMod] + h)
      - moduleCost(m_moduleFlow[newMod], m_moduleFlf[newMod], m_moduleEntropy[newMod]);
  return -(dOld + dNew); // correction = -sum_m c_m
}

void LossyCorrection::applyMove(int leaf, int oldMod, int newMod)
{
  if (oldMod == newMod)
    return;
  const double f = m_leafFlow[leaf], lf = m_leafFlf[leaf], h = m_leafEntropy[leaf];
  m_moduleFlow[oldMod] -= f;
  m_moduleFlf[oldMod] -= lf;
  m_moduleEntropy[oldMod] -= h;
  m_moduleFlow[newMod] += f;
  m_moduleFlf[newMod] += lf;
  m_moduleEntropy[newMod] += h;
}

double LossyCorrection::mergeDelta(int a, int b) const
{
  const double ca = moduleCost(m_moduleFlow[a], m_moduleFlf[a], m_moduleEntropy[a]);
  const double cb = moduleCost(m_moduleFlow[b], m_moduleFlf[b], m_moduleEntropy[b]);
  const double cab = moduleCost(m_moduleFlow[a] + m_moduleFlow[b],
                                m_moduleFlf[a] + m_moduleFlf[b],
                                m_moduleEntropy[a] + m_moduleEntropy[b]);
  return -(cab - ca - cb); // change in -sum_m c_m
}

void LossyCorrection::applyMerge(int a, int b)
{
  m_moduleFlow[b] += m_moduleFlow[a];
  m_moduleFlf[b] += m_moduleFlf[a];
  m_moduleEntropy[b] += m_moduleEntropy[a];
  m_moduleFlow[a] = m_moduleFlf[a] = m_moduleEntropy[a] = 0.0;
}

std::unique_ptr<ColumnarCorrection> LossyCorrection::sliceForLeaves(const std::vector<int>& globalLeafIds) const
{
  const int n = static_cast<int>(globalLeafIds.size());
  std::vector<double> flow(n), entropy(n);
  for (int j = 0; j < n; ++j) {
    const int g = globalLeafIds[j];
    flow[j] = m_leafFlow[g];
    entropy[j] = m_leafEntropy[g];
  }
  return std::make_unique<LossyCorrection>(std::move(flow), std::move(entropy), m_lambda);
}

} // namespace infomap
