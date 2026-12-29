/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarProblem.h"
#include "../../utils/infomath.h"

#include <algorithm>
#include <utility>

namespace infomap {

ColumnarProblem::ColumnarProblem(std::unique_ptr<const ColumnarLevel> owned, const ColumnarLevel& leaves, const ColumnarBoundaryFlow& flow, unsigned long seed, ColumnarRunContext run)
    : m_ownedLeaves(std::move(owned)), m_leaves(&leaves), m_flow(flow), m_seed(seed), m_run(std::move(run)), m_numLeavesOfWhole(leaves.n)
{
  for (const double unitFlow : leaves.flow)
    m_leafFlowLogFlow += infomath::plogp(unitFlow);
}

ColumnarProblem::ColumnarProblem(ColumnarLevel leaves, const ColumnarBoundaryFlow& flow, unsigned long seed, ColumnarRunContext run)
    : ColumnarProblem(nullptr, leaves, flow, seed, std::move(run))
{
  m_ownedLeaves = std::make_unique<const ColumnarLevel>(std::move(leaves));
  m_leaves = m_ownedLeaves.get();
}

ColumnarProblem ColumnarProblem::withBorrowedLeaves(const ColumnarLevel& leaves, const ColumnarBoundaryFlow& flow, unsigned long seed, ColumnarRunContext run)
{
  return { nullptr, leaves, flow, seed, std::move(run) };
}

ColumnarProblem ColumnarProblem::part(ColumnarLevel units, double exitFlow) const
{
  ColumnarProblem problem(std::move(units), m_flow, m_seed, m_run);
  problem.m_exitFlow = exitFlow;
  problem.m_numLeavesOfWhole = m_numLeavesOfWhole;
  return problem;
}

ColumnarProblem ColumnarProblem::ofModules(ColumnarLevel modules) const
{
  ColumnarBoundaryFlow::useEnterFlow(modules);
  return part(std::move(modules), 0.0);
}

void ColumnarProblem::addCorrectionsForLeaves(const ColumnarProblem& whole, const IdVector<int>& leaves)
{
  for (const auto& correction : whole.m_corrections)
    if (correction->participatesInMoveLoop())
      if (auto slice = correction->sliceForLeaves(leaves))
        addCorrection(std::move(slice));
}

void ColumnarProblem::addCorrectionsForTopModules(const ColumnarProblem& whole)
{
  for (const auto& correction : whole.m_corrections)
    if (auto copy = correction->topLevelCopy())
      addCorrection(std::move(copy));
}

bool ColumnarProblem::hasAttributeCorrections() const
{
  return std::any_of(m_corrections.begin(), m_corrections.end(), [](const auto& c) { return c->participatesInModuleMoves() && c->leafAttribute() != nullptr; });
}

bool ColumnarProblem::hasProposingCorrections() const
{
  return std::any_of(m_corrections.begin(), m_corrections.end(), [](const auto& c) { return c->participatesInMoveLoop() && c->proposesMoveTargets(); });
}

int ColumnarProblem::targetTopModules() const
{
  int target = 0;
  for (const auto& correction : m_corrections)
    target = std::max(target, correction->targetTopModules());
  return target;
}

} // namespace infomap
