/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "HierarchyTuner.h"
#include "ColumnarMoveLoop.h"
#include "ColumnarProblem.h"
#include "ColumnarTwoLevel.h"
#include "LeafModuleMerge.h"
#include "LeafPartition.h"
#include "ModulePieces.h"
#include "StackScorer.h"
#include "UnitMover.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../core/IdVector.h"

#include <utility>

namespace infomap {

namespace {

  // Groups the units below the top modules in new top modules. Returns whether there are any.
  bool regroupTopModules(ColumnarStack& stack, const ColumnarProblem& whole)
  {
    const int k = stack.topLevel() - 1;
    if (k < 1)
      return false; // They have leaf nodes in them
    ColumnarProblem problem = whole.ofModules(stack.level(k));
    problem.addCorrectionsForTopModules(whole);
    LeafPartition found = ColumnarTwoLevel(problem).optimize();
    if (found.numModules <= 1 || found.numModules == stack.size(k))
      return false;
    stack.setModules(k, std::move(found.module), found.numModules);
    return true;
  }

} // namespace

HierarchyTuner::HierarchyTuner(const StackScorer& scorer, UnitMover& mover)
    : m_scorer(scorer), m_problem(scorer.problem()), m_mover(mover), m_pieceMover(scorer, mover) {}

bool HierarchyTuner::coarsen(HierarchyPartition& partition, bool isGiven) const
{
  const bool isMerged = editIfShorter(partition, m_scorer, [&](ColumnarStack& stack) { return mergeLeafModules(stack, m_problem, isGiven); });
  const bool isRegrouped = editIfShorter(partition, m_scorer, [&](ColumnarStack& stack) { return regroupTopModules(stack, m_problem); });
  return isMerged || isRegrouped;
}

void HierarchyTuner::coarsenFully(HierarchyPartition& partition, int maxRounds, bool isGiven) const
{
  for (int round = 0; round < maxRounds; ++round) {
    m_problem.pollInterrupt();
    if (!coarsen(partition, isGiven))
      return;
  }
}

bool HierarchyTuner::tuneLeaves(HierarchyPartition& partition, bool asksCorrections) const
{
  MoveLoopOptions options;
  options.asksCorrections = asksCorrections;
  m_mover.useLeaves();
  const IdVector<int>& module = m_mover.move(&partition.stack.assign(0), options);
  const Renumbering newId(module, m_problem.numLeaves());
  return editIfShorter(partition, m_scorer, [&](ColumnarStack& stack) {
    stack.setModules(0, newId.of(module), newId.size());
    return true;
  });
}

void HierarchyTuner::tuneModules(HierarchyPartition& partition) const
{
  double before = partition.codelength;
  const ModulePieces groups = piecesWithSameAttribute(partition.stack, m_problem);
  if (groups.size() > 0)
    m_pieceMover.improve(partition, 0, groups);
  coarsenFully(partition);

  // The leaf nodes are tuned already if nothing has changed, as with the map equation alone
  while (partition.codelength < before - minImprovement) {
    tuneLeaves(partition);
    before = partition.codelength;
    coarsenFully(partition);
  }
}

void HierarchyTuner::tuneTwoLevel(HierarchyPartition& partition) const
{
  while (tuneLeaves(partition))
    m_problem.pollInterrupt();
  partition.leavesAreTuned = true;
  tuneModules(partition);
}

bool HierarchyTuner::removeLowestModules(HierarchyPartition& partition, double codelengthToBeat) const
{
  const double before = partition.codelength;
  ColumnarStack::Attempt attempt(partition.stack);
  const auto removeOnce = [&] {
    return partition.stack.numLevels() > 2 && editIfShorter(partition, m_scorer, [](ColumnarStack& stack) {
             stack.removeLevel(1);
             return true;
           });
  };
  while (removeOnce()) {
  }
  if (partition.codelength < before && partition.codelength < codelengthToBeat - minImprovement) {
    attempt.keep();
    return true;
  }
  partition.codelength = before;
  return false;
}

void HierarchyTuner::removeLowestModulesAndTune(HierarchyPartition& partition) const
{
  if (partition.stack.numLevels() > 2 && removeLowestModules(partition, m_scorer.oneLevelCodelength()) && partition.stack.numLevels() == 2)
    tuneTwoLevel(partition);
}

} // namespace infomap
