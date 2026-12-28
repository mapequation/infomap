/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "HierarchyGrowth.h"
#include "ColumnarProblem.h"
#include "StackScorer.h"
#include "../utils/infomath.h"

#include <cstdlib>
#include <utility>

namespace infomap {

namespace {

  // Of the root, with the top modules in it
  double indexCodelengthOf(const ColumnarStack& stack)
  {
    using infomath::plogp;
    double sumEnter = 0.0, sumEnterLogEnter = 0.0;
    for (const double enter : stack.level(stack.topLevel()).enter) {
      sumEnter += enter;
      sumEnterLogEnter += plogp(enter);
    }
    return plogp(sumEnter) - sumEnterLogEnter;
  }

} // namespace

HierarchyPartition HierarchyGrowth::growBest(std::initializer_list<unsigned int> maxPasses)
{
  m_sharesFirstPass = maxPasses.size() > 1;
  HierarchyPartition best;
  for (const unsigned int& limit : maxPasses) {
    const bool isLast = &limit == maxPasses.end() - 1;
    HierarchyPartition grown = grow(isLast ? std::move(m_bottom) : m_bottom, limit);
    if (grown.isBetterThan(best))
      best = std::move(grown);
  }
  return best;
}

HierarchyPartition HierarchyGrowth::grow(HierarchyPartition partition, unsigned int maxPasses)
{
  ColumnarStack& stack = partition.stack;
  const int target = m_scorer.problem().targetTopModules();
  LeafPartition above;
  while (stack.numTopModules() > 1) {
    m_scorer.problem().pollInterrupt();
    above = searchAbove(stack, maxPasses);
    const bool isNewLevel = above.numModules > 1 && above.numModules < stack.numTopModules();
    if (!isNewLevel || above.codelength >= indexCodelengthOf(stack) - minImprovement || above.numModules < target)
      break;
    stack.pushLevel(std::move(above.module), above.numModules);
  }
  if (target > 0 && stack.numTopModules() > target)
    addLevelNearTarget(stack, target, above);
  partition.codelength = m_scorer.score(stack);
  return partition;
}

LeafPartition HierarchyGrowth::searchAbove(const ColumnarStack& stack, unsigned int maxPasses)
{
  const ColumnarProblem problem = m_scorer.problem().ofModules(stack.level(stack.topLevel()));
  ColumnarTwoLevel search(problem);
  const bool isSecondLevel = stack.topLevel() == 1;
  if (m_sharesFirstPass && isSecondLevel) {
    search.keepFirstPass();
    search.startAfter(m_firstPass);
  }
  TwoLevelOptions options;
  options.maxPasses = maxPasses;
  options.tunesLeaves = maxPasses == 0;
  LeafPartition found = search.optimize(options);
  if (m_firstPass == nullptr && isSecondLevel)
    m_firstPass = search.firstPass();
  return found;
}

// Group the top modules with the number of groups in the codelength, and keep that if it pays.
// `tooFew` is where the search for the next level ended.
void HierarchyGrowth::addLevelNearTarget(ColumnarStack& stack, int target, const LeafPartition& tooFew) const
{
  const ColumnarProblem& whole = m_scorer.problem();
  whole.pollInterrupt();
  const int numTopModules = stack.numTopModules();
  ColumnarProblem problem = whole.ofModules(stack.level(stack.topLevel()));
  problem.addCorrectionsForTopModules(whole);
  ColumnarTwoLevel search(problem);
  LeafPartition best = search.optimize();
  if (tooFew.numModules > 1 && tooFew.numModules < numTopModules) {
    TwoLevelOptions options;
    options.start = &tooFew.module;
    LeafPartition found = search.optimize(options);
    if (found.isBetterThan(best))
      best = std::move(found);
  }
  const int distance = numTopModules - target; // One bit for each module too many
  const bool isNewLevel = best.numModules > 1 && best.numModules < numTopModules;
  if (isNewLevel && std::abs(best.numModules - target) <= distance && best.codelength < indexCodelengthOf(stack) + distance - minImprovement)
    stack.pushLevel(std::move(best.module), best.numModules);
}

} // namespace infomap
