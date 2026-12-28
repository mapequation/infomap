/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MemCorrection.h"
#include "ColumnarMapEquation.h"
#include "StackCodelength.h"
#include "../core/ColumnarStack.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <iterator>
#include <unordered_map>

namespace infomap {

using infomath::plogp;

namespace {

  // Numbers from 0 in the order the ids first appear
  IdVector<int> numbered(const IdVector<int>& ids)
  {
    std::unordered_map<int, int> numberOf;
    numberOf.reserve(ids.size());
    IdVector<int> numbers;
    numbers.reserve(ids.size());
    for (const int id : ids)
      numbers.push_back(numberOf.emplace(id, static_cast<int>(numberOf.size())).first->second);
    return numbers;
  }

  int countOf(const IdVector<int>& numbers)
  {
    return numbers.empty() ? 0 : *std::max_element(numbers.begin(), numbers.end()) + 1;
  }

  // What is gained when flow joins other flow of the same physical node, or lost when it leaves
  double shrinkage(double flow, double added) { return plogp(flow) - plogp(flow + added); }

  // Two lists ordered by physical node as one
  IdVector<std::pair<int, double>> merged(const IdVector<std::pair<int, double>>& a, const IdVector<std::pair<int, double>>& b)
  {
    IdVector<std::pair<int, double>> all;
    all.reserve(a.size() + b.size());
    std::merge(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(all), [](const auto& x, const auto& y) { return x.first < y.first; });
    std::size_t last = 0;
    for (std::size_t i = 1; i < all.size(); ++i) {
      if (all[i].first == all[last].first)
        all[last].second += all[i].second;
      else
        all[++last] = all[i];
    }
    if (!all.empty())
      all.resize(last + 1);
    return all;
  }

} // namespace

MemCorrection::MemCorrection(const IdVector<int>& leafPhysical, IdVector<double> leafFlow)
    : m_leafPhysical(numbered(leafPhysical)), m_leafFlow(std::move(leafFlow)), m_statesOf(m_leafPhysical, countOf(m_leafPhysical))
{
  for (const double flow : m_leafFlow)
    m_leafFlowLogFlow += plogp(flow);
  IdVector<int> numStates(numPhysical());
  for (int physical = 0; physical < numPhysical(); ++physical)
    numStates[physical] = m_statesOf.numUnits(physical);
  m_leafTableStart = PhysicalFlows::tableStarts(numStates);
}

double MemCorrection::termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  if (!stack.hasModules())
    return 0.0;
  if (breakdown != nullptr)
    for (int leaf = 0; leaf < stack.size(0); ++leaf)
      breakdown->moduleTerm[1][stack.leafModule(leaf)] += plogp(m_leafFlow[leaf]);

  double sum = 0.0;
  IdVector<double> flowIn(stack.size(1), 0.0); // The flow of the physical node at hand in each module
  IdVector<int> modules; // Those with flow. One that got a state without flow first can be there twice.
  for (int physical = 0; physical < numPhysical(); ++physical) {
    for (const int state : m_statesOf[physical]) {
      const int module = stack.leafModule(state);
      if (flowIn[module] == 0.0)
        modules.push_back(module);
      flowIn[module] += m_leafFlow[state];
    }
    for (const int module : modules) {
      const double term = plogp(flowIn[module]);
      sum += term;
      if (breakdown != nullptr)
        breakdown->moduleTerm[1][module] -= term;
      flowIn[module] = 0.0;
    }
    modules.clear();
  }
  return m_leafFlowLogFlow - sum;
}

std::unique_ptr<ColumnarCorrection> MemCorrection::sliceForLeaves(const IdVector<int>& leaves) const
{
  return std::make_unique<MemCorrection>(valuesAt(m_leafPhysical, leaves), valuesAt(m_leafFlow, leaves));
}

void MemCorrection::setUnits(const IdVector<int>& leafToUnit, int numUnits)
{
  m_unitPhysical.assign(numUnits, {});
  IdVector<int> numUnitsWith(numPhysical(), 0);
  for (int physical = 0; physical < numPhysical(); ++physical) {
    for (const int state : m_statesOf[physical]) {
      auto& inUnit = m_unitPhysical[leafToUnit[state]];
      if (inUnit.empty() || inUnit.back().physical != physical) {
        inUnit.push_back({ physical, 0.0, 0.0 });
        ++numUnitsWith[physical];
      }
      inUnit.back().flow += m_leafFlow[state];
    }
  }
  for (auto& inUnit : m_unitPhysical)
    for (PhysicalInUnit& part : inUnit)
      part.flowLogFlow = plogp(part.flow);
  m_unitTableStart = PhysicalFlows::tableStarts(numUnitsWith);
}

template <typename Function>
void MemCorrection::forEachPhysical(int unit, Function function) const
{
  if (unitsAreLeaves()) {
    function(m_leafPhysical[unit], m_leafFlow[unit]);
    return;
  }
  for (const PhysicalInUnit& part : m_unitPhysical[unit])
    function(part.physical, part.flow);
}

double MemCorrection::initMoveLoop(const IdVector<int>& unitModule, int numModules)
{
  m_mainModules.clear();
  m_modulePhysical.clear();
  // unitMoveDeltas() needs the tables
  m_flows.reset(numModules, unitsAreLeaves() ? m_leafTableStart : m_unitTableStart, unitsAreLeaves());

  IdVector<const double*> flows; // Each that is not zero, once
  if (unitsAreLeaves())
    flows.reserve(unitModule.size());
  for (int unit = 0; unit < static_cast<int>(unitModule.size()); ++unit) {
    forEachPhysical(unit, [&](int physical, double added) {
      double& flow = m_flows.addUnit(unitModule[unit], physical);
      if (flow == 0.0 && added != 0.0)
        flows.push_back(&flow);
      flow += added;
    });
  }
  double sum = 0.0;
  for (const double* flow : flows)
    sum += plogp(*flow);
  return m_leafFlowLogFlow - sum;
}

double MemCorrection::moveDelta(int unit, int oldModule, int newModule, VisitCache& visit) const
{
  if (oldModule == newModule)
    return 0.0;
  if (unitsAreLeaves())
    return leafMoveDelta(unit, oldModule, newModule, visit);
  double delta = 0.0;
  for (const PhysicalInUnit& part : m_unitPhysical[unit]) {
    const double inOld = m_flows.flow(oldModule, part.physical), inNew = m_flows.flow(newModule, part.physical);
    const double oldTerm = inOld == 0.0 ? 0.0 : shrinkage(inOld, -part.flow);
    const double newTerm = inNew == 0.0 ? -part.flowLogFlow : shrinkage(inNew, part.flow);
    delta += oldTerm + newTerm;
  }
  return delta;
}

double MemCorrection::leafMoveDelta(int leaf, int oldModule, int newModule, VisitCache& visit) const
{
  const int physical = m_leafPhysical[leaf];
  const double flow = m_leafFlow[leaf];
  if (!visit.filled) {
    visit.oldTerm = shrinkage(m_flows.flow(oldModule, physical), -flow);
    visit.unitTerm = plogp(flow);
    visit.filled = true;
  }
  // Most modules do not hold the physical node, and then its term is that of the state node
  const double inNew = m_flows.flow(newModule, physical);
  return visit.oldTerm + (inNew == 0.0 ? -visit.unitTerm : shrinkage(inNew, flow));
}

void MemCorrection::moveDeltas(int unit, int oldModule, const MoveCandidates& candidates, const IdVector<int>& unitModule, VisitCache& visit, double* deltas) const
{
  if (unitsAreLeaves())
    leafMoveDeltas(unit, oldModule, candidates, unitModule, visit, deltas);
  else
    unitMoveDeltas(unit, oldModule, candidates, deltas);
}

void MemCorrection::leafMoveDeltas(int leaf, int oldModule, const MoveCandidates& candidates, const IdVector<int>& leafModule, VisitCache& visit, double* deltas) const
{
  const int physical = m_leafPhysical[leaf];
  if (static_cast<std::size_t>(m_statesOf.numUnits(physical)) > candidates.size()) {
    for (std::size_t i = 0; i < candidates.size(); ++i)
      deltas[i] = moveDelta(leaf, oldModule, candidates.list()[i].module, visit);
    return;
  }
  // The physical node has few states, so the modules that hold it are found from those
  const double flow = m_leafFlow[leaf];
  visit.oldTerm = shrinkage(m_flows.flow(oldModule, physical), -flow);
  visit.unitTerm = plogp(flow);
  visit.filled = true;
  std::fill_n(deltas, candidates.size(), visit.oldTerm - visit.unitTerm);
  for (const int state : m_statesOf[physical]) {
    const int module = leafModule[state];
    const int place = candidates.find(module);
    if (place < 0 || module == oldModule)
      continue;
    const double inNew = m_flows.flow(module, physical);
    if (inNew != 0.0)
      deltas[place] = visit.oldTerm + shrinkage(inNew, flow);
  }
}

void MemCorrection::unitMoveDeltas(int unit, int oldModule, const MoveCandidates& candidates, double* deltas) const
{
  // First as if no candidate held any physical node of the unit
  double unshared = 0.0;
  for (const PhysicalInUnit& part : m_unitPhysical[unit]) {
    const double inOld = m_flows.flow(oldModule, part.physical);
    unshared += (inOld == 0.0 ? 0.0 : shrinkage(inOld, -part.flow)) - part.flowLogFlow;
  }
  std::fill_n(deltas, candidates.size(), unshared);

  // Then what those that do hold it gain
  for (const PhysicalInUnit& part : m_unitPhysical[unit]) {
    if (part.flow == 0.0)
      continue;
    const auto share = [&](std::size_t candidate, double inNew) {
      deltas[candidate] += shrinkage(inNew, part.flow) + part.flowLogFlow;
    };
    // To read a table from end to end is faster than to look up a fourth as many modules in it
    if (m_flows.tableSize(part.physical) <= 4 * candidates.size()) {
      for (const PhysicalFlows::Entry& entry : m_flows.entriesOf(part.physical)) {
        if (entry.module < 0 || entry.flow == 0.0 || entry.module == oldModule)
          continue;
        const int place = candidates.find(entry.module);
        if (place >= 0)
          share(static_cast<std::size_t>(place), entry.flow);
      }
    } else {
      for (std::size_t i = 0; i < candidates.size(); ++i) {
        const int module = candidates.list()[i].module;
        const double inNew = module == oldModule ? 0.0 : m_flows.flow(module, part.physical);
        if (inNew != 0.0)
          share(i, inNew);
      }
    }
  }
}

void MemCorrection::prefetchMoveDeltas(int unit) const
{
  if (unitsAreLeaves())
    m_flows.prefetch(m_leafPhysical[unit]);
}

void MemCorrection::applyMove(int unit, int oldModule, int newModule)
{
  if (oldModule == newModule)
    return;
  forEachPhysical(unit, [&](int physical, double flow) {
    m_flows.removeUnit(oldModule, physical, flow);
    double& inNew = m_flows.addUnit(newModule, physical);
    inNew += flow;
    m_mainModules.afterMove(physical, oldModule, newModule, inNew, m_flows);
  });
}

void MemCorrection::prepareMoveTargets(int leaf, const IdVector<int>& leafModule)
{
  const int physical = m_leafPhysical[leaf];
  m_mainModules.update(physical, numPhysical(), m_statesOf[physical], leafModule, m_flows);
}

void MemCorrection::proposeMoveTargets(int leaf, IdVector<int>& modules) const
{
  const int module = m_mainModules.of(m_leafPhysical[leaf]);
  if (module >= 0)
    modules.push_back(module);
}

void MemCorrection::prepareMerges(const IdVector<int>& leafModule, int numModules)
{
  m_modulePhysical.assign(numModules, {});
  m_moduleTotal.assign(numModules, {});
  for (int physical = 0; physical < numPhysical(); ++physical) {
    for (const int state : m_statesOf[physical]) {
      const double flow = m_leafFlow[state];
      if (flow == 0.0)
        continue;
      PhysicalList& inModule = m_modulePhysical[leafModule[state]];
      if (inModule.empty() || inModule.back().first != physical)
        inModule.emplace_back(physical, 0.0);
      inModule.back().second += flow;
      m_moduleTotal[leafModule[state]].flow += flow;
    }
  }
  for (TotalFlow& total : m_moduleTotal)
    total.flowLogFlow = plogp(total.flow);
}

double MemCorrection::mergeDelta(int from, int into) const
{
  // A physical node that only one of them holds keeps its term
  double gain = 0.0;
  for (const auto& physical : m_modulePhysical[from]) {
    const double inInto = m_flows.flow(into, physical.first);
    if (inInto != 0.0)
      gain += plogp(physical.second + inInto) - plogp(physical.second) - plogp(inInto);
  }
  return -gain;
}

double MemCorrection::mergeDeltaLowerBound(int from, int into) const
{
  // By the log-sum inequality the gain is at most what it would be if all flow of the two modules
  // was that of one physical node
  const TotalFlow &a = m_moduleTotal[from], &b = m_moduleTotal[into];
  const double gain = plogp(a.flow + b.flow) - a.flowLogFlow - b.flowLogFlow;
  return -gain - boundRounding;
}

void MemCorrection::applyMerge(int from, int into)
{
  for (const auto& physical : m_modulePhysical[from])
    m_flows.merge(from, into, physical.first, physical.second);
  m_modulePhysical[into] = merged(m_modulePhysical[into], m_modulePhysical[from]);
  m_modulePhysical[from] = {};
  m_moduleTotal[into].flow += m_moduleTotal[from].flow;
  m_moduleTotal[into].flowLogFlow = plogp(m_moduleTotal[into].flow);
  m_moduleTotal[from] = {};
}

} // namespace infomap
