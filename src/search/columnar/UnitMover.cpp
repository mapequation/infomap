/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "UnitMover.h"
#include "ColumnarProblem.h"
#include "../../core/columnar/ColumnarIds.h"

#include <algorithm>

namespace infomap {

UnitMover::UnitMover(const ColumnarProblem& problem) : m_problem(problem), m_units(&problem.leaves()) {}

void UnitMover::useLeaves()
{
  m_units = &m_problem.leaves();
  m_leafToGroup = nullptr;
  m_corrections.clear();
  for (const auto& correction : m_problem.corrections()) {
    correction->resetUnitsToLeaves();
    if (takesPart(*correction))
      m_corrections.push_back(correction.get());
  }
}

void UnitMover::useGroups(const ColumnarLevel& groups, const IdVector<int>& leafToGroup)
{
  m_units = &groups;
  m_leafToGroup = &leafToGroup;
  m_corrections.clear();
  for (const auto& correction : m_problem.corrections()) {
    if (takesPart(*correction) && correction->participatesInModuleMoves()) {
      correction->setUnits(leafToGroup, groups.n);
      m_corrections.push_back(correction.get());
    }
  }
}

void UnitMover::useModules(const ColumnarLevel& modules)
{
  m_units = &modules;
  m_leafToGroup = nullptr;
  m_corrections.clear();
}

const IdVector<int>& UnitMover::move(const IdVector<int>* start, const MoveLoopOptions& options)
{
  if (start != nullptr)
    m_partition.reset(*m_units, m_problem, *start);
  else
    m_partition.reset(*m_units, m_problem);
  m_correctionSum = m_moveLoop.run(m_partition, *m_units, m_corrections, m_problem, options);
  return m_partition.modules();
}

LeafPartition UnitMover::improve(const IdVector<int>* start, const MoveLoopOptions& options)
{
  const IdVector<int>& module = move(start, options);
  const Renumbering newId(module, m_units->n);
  LeafPartition result;
  result.module = m_leafToGroup != nullptr ? newId.of(module, *m_leafToGroup) : newId.of(module);
  result.numModules = newId.size();

  double correctionSum = m_correctionSum;
  if (m_leafToGroup != nullptr)
    for (const auto& correction : m_problem.corrections())
      if (takesPart(*correction) && !correction->participatesInModuleMoves())
        correctionSum += correction->initMoveLoop(result.module, result.numModules);
  result.codelength = m_partition.codelength() + correctionSum;
  return result;
}

void UnitMover::releaseBuffers()
{
  m_partition = ModulePartition();
  m_moveLoop = ColumnarMoveLoop();
}

bool UnitMover::correctsGroups() const
{
  const auto& corrections = m_problem.corrections();
  return std::any_of(corrections.begin(), corrections.end(), [&](const auto& c) { return takesPart(*c) && c->participatesInModuleMoves(); });
}

} // namespace infomap
