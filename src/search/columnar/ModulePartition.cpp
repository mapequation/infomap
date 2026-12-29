/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModulePartition.h"
#include "ColumnarProblem.h"
#include "../../core/ColumnarIds.h"

#include <numeric>

namespace infomap {

void ModulePartition::reset(const ColumnarLevel& units, const ColumnarProblem& problem)
{
  m_module.resize(units.n);
  std::iota(m_module.begin(), m_module.end(), 0);
  m_flow.resize(units.n);
  for (int unit = 0; unit < units.n; ++unit)
    m_flow[unit] = ModuleFlow({ units.flow[unit], units.enter[unit], units.exit[unit] });
  m_numUnits.assign(units.n, 1);
  m_emptyModules.clear();
  m_teleport.reset(problem.flow(), units);
  updateSums(problem);
}

void ModulePartition::reset(const ColumnarLevel& units, const ColumnarProblem& problem, const IdVector<int>& module)
{
  reset(units, problem);
  // The logarithms are taken once at the end instead of for each unit
  for (int unit = 0; unit < units.n; ++unit)
    if (module[unit] != unit)
      place(units, unit, module[unit]);
  for (ModuleFlow& flow : m_flow)
    flow.updateTerms(); // Of the empty modules too, as a unit can move there
  updateSums(problem);
  for (int m = 0; m < units.n; ++m)
    if (m_numUnits[m] == 0)
      m_emptyModules.push_back(m);
}

void ModulePartition::place(const ColumnarLevel& units, int unit, int to)
{
  const int from = m_module[unit];
  double exitToOwn = 0.0, enterFromOwn = 0.0, exitToNew = 0.0, enterFromNew = 0.0;
  for (const auto link : rowPositions(units.outStart, unit)) {
    const int module = m_module[units.outTarget[link]];
    if (module == from)
      exitToOwn += units.outFlow[link];
    else if (module == to)
      exitToNew += units.outFlow[link];
  }
  for (const auto link : rowPositions(units.inStart, unit)) {
    const int module = m_module[units.inTarget[link]];
    if (module == from)
      enterFromOwn += units.inFlow[link];
    else if (module == to)
      enterFromNew += units.inFlow[link];
  }
  const double flowToOwn = enterFromOwn + exitToOwn + m_teleport.betweenOwn(units, unit, from);
  const double flowToNew = enterFromNew + exitToNew + m_teleport.between(units, unit, to);
  const FlowRates rates { units.flow[unit], units.enter[unit], units.exit[unit] };
  static_cast<FlowRates&>(m_flow[from]) = ratesWithout(m_flow[from], rates, flowToOwn);
  static_cast<FlowRates&>(m_flow[to]) = ratesWith(m_flow[to], rates, flowToNew);
  m_teleport.move(units, unit, from, to);
  --m_numUnits[from];
  ++m_numUnits[to];
  m_module[unit] = to;
}

void ModulePartition::updateSums(const ColumnarProblem& problem)
{
  double enter = 0.0;
  m_enterLogEnter = m_exitLogExit = m_flowLogFlow = 0.0;
  for (std::size_t module = 0; module < m_flow.size(); ++module) {
    if (m_numUnits[module] == 0)
      continue;
    const ModuleFlow& flow = m_flow[module];
    enter += flow.enter;
    m_enterLogEnter += flow.enterLogEnter;
    m_exitLogExit += flow.exitLogExit;
    m_flowLogFlow += flow.flowLogFlow;
  }
  m_index = IndexFlow(enter + problem.exitFlow());
  m_leafFlowLogFlow = problem.leafFlowLogFlow();
  updateCodelength();
}

ModulePartition::Move ModulePartition::moveOf(const ColumnarLevel& units, int unit, int to, double flowToOwn, double flowToNew) const
{
  const int from = m_module[unit];
  const FlowRates rates { units.flow[unit], units.enter[unit], units.exit[unit] };
  Move move { unit, from, to, ModuleFlow(ratesWithout(m_flow[from], rates, flowToOwn)), ModuleFlow(ratesWith(m_flow[to], rates, flowToNew)), {} };
  move.indexAfter = IndexFlow(m_index.enter - m_flow[from].enter - m_flow[to].enter + move.fromAfter.enter + move.toAfter.enter);
  return move;
}

double ModulePartition::changeOf(const Move& move) const
{
  return move.indexAfter.enterLogEnter - m_index.enterLogEnter
      + (move.fromAfter.codelength() - m_flow[move.from].codelength()) + (move.toAfter.codelength() - m_flow[move.to].codelength());
}

void ModulePartition::applyWithoutTeleport(const Move& move)
{
  const ModuleFlow &fromAfter = move.fromAfter, &toAfter = move.toAfter;
  ModuleFlow &from = m_flow[move.from], &to = m_flow[move.to];
  m_enterLogEnter += -from.enterLogEnter - to.enterLogEnter + fromAfter.enterLogEnter + toAfter.enterLogEnter;
  m_exitLogExit += -from.exitLogExit - to.exitLogExit + fromAfter.exitLogExit + toAfter.exitLogExit;
  m_flowLogFlow += -from.flowLogFlow - to.flowLogFlow + fromAfter.flowLogFlow + toAfter.flowLogFlow;
  m_index = move.indexAfter;
  updateCodelength();
  from = fromAfter;
  to = toAfter;

  if (m_numUnits[move.to]++ == 0)
    m_emptyModules.pop_back();
  if (--m_numUnits[move.from] == 0)
    m_emptyModules.push_back(move.from);
  m_module[move.unit] = move.to;
}

ColumnarLevel ModulePartition::aggregate(const ColumnarLevel& units, const ColumnarProblem& problem) const
{
  const Renumbering newId(m_module, units.n);
  ColumnarLevel modules;
  modules.n = newId.size();
  for (auto* column : { &modules.flow, &modules.enter, &modules.exit })
    column->resize(modules.n);
  const bool teleports = !units.teleFlow.empty();
  if (teleports) {
    modules.teleFlow.resize(modules.n);
    modules.teleWeight.resize(modules.n);
  }
  for (int old = 0; old < units.n; ++old) {
    const int module = newId[old];
    if (module < 0)
      continue;
    modules.flow[module] = m_flow[old].flow;
    modules.enter[module] = m_flow[old].enter;
    modules.exit[module] = m_flow[old].exit;
    if (!teleports)
      continue;
    modules.teleFlow[module] = m_teleport.flowOf(old);
    modules.teleWeight[module] = m_teleport.weightOf(old);
  }
  problem.flow().aggregateLinksAndLayers(units, newId.of(m_module), modules.n, modules);
  return modules;
}

} // namespace infomap
