/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarHierarchy.h"
#include "HierarchyGrowth.h"
#include "HierarchyRepair.h"
#include "LayerRefinement.h"
#include "StackTuner.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace infomap {

namespace {

  // How much longer than a grown hierarchy, as a share, a two-level partition can be before its leaf
  // nodes are tuned, for it to be worth tuning
  constexpr double maxTuningGain = 0.005;

} // namespace

ColumnarHierarchy::ColumnarHierarchy(ColumnarProblem problem, const HierarchyOptions& options)
    : m_problem(std::move(problem)),
      m_options(options),
      m_twoLevel(m_problem),
      m_scorer(m_problem, options.isNonRedundant),
      m_tuner(m_scorer, m_twoLevel.mover())
{
  m_partition.stack.bind(m_problem.leaves(), m_problem.flow());
}

bool ColumnarHierarchy::setPartition(const std::vector<std::vector<int>>& leafPaths)
{
  if (static_cast<int>(leafPaths.size()) != m_problem.numLeaves() || !m_partition.stack.setFromLeafPaths(leafPaths))
    return false;
  m_partition.codelength = m_scorer.score(m_partition.stack);
  m_partition.leavesAreTuned = false;
  return true;
}

// ===================================================
// A new search
// ===================================================

void ColumnarHierarchy::optimize(const TrialOptions& options)
{
  Candidates found = findCandidates({ 0, 1 }, options.isFlatFirst);
  m_twoLevel.mover().releaseBuffers();
  m_partition = std::move(found.grown);
  if (options.worseThanOneModule != WorseThanOneModule::giveUp || !isWorseThanOneModule(m_partition)) {
    LayerRefinement(m_scorer).refine(m_partition, m_options.maxSweeps, m_options.minSweepGain);
    if (options.worseThanOneModule != WorseThanOneModule::giveUpAfterSweeps || !isWorseThanOneModule(m_partition)) {
      m_twoLevel.dropFirstPass(); // Only a run that ends in one module starts after it
      m_tuner.coarsenFully(m_partition, m_options.maxSweeps);
    }
    m_tuner.removeLowestModulesAndTune(m_partition);
  }
  if (found.twoLevel.isBetterThan(m_partition))
    m_partition = std::move(found.twoLevel);
}

void ColumnarHierarchy::optimizeFast(const TrialOptions& options)
{
  Candidates found = findCandidates({ 0 }, options.isFlatFirst);
  m_partition = std::move(found.grown);
  const auto givesUpIf = [&](WorseThanOneModule when) {
    return options.worseThanOneModule == when && found.twoLevel.codelength >= m_partition.codelength && isWorseThanOneModule(m_partition);
  };
  if (givesUpIf(WorseThanOneModule::giveUp))
    return;
  if (!m_partition.leavesAreTuned && m_partition.stack.numLevels() > 2)
    LayerRefinement(m_scorer).refineLevelAbove(m_partition, 0);
  m_tuner.removeLowestModulesAndTune(m_partition);
  if (givesUpIf(WorseThanOneModule::giveUpAfterSweeps))
    return;
  m_tuner.coarsenFully(m_partition, m_options.maxSweeps);
  if (found.twoLevel.isBetterThan(m_partition))
    m_partition = std::move(found.twoLevel);
}

void ColumnarHierarchy::optimizeTwoLevel()
{
  m_partition = withStack(m_twoLevel.optimize());
  m_partition.codelength = m_scorer.score(m_partition.stack);
  m_tuner.tuneModules(m_partition);
}

ColumnarHierarchy::Candidates ColumnarHierarchy::findCandidates(std::initializer_list<unsigned int> growthLimits, bool isFlatFirst)
{
  Candidates found;
  if (!isFlatFirst) {
    LeafPartition small = findSmallModules();
    m_twoLevel.mover().releaseBuffers();
    found.grown = HierarchyGrowth(m_scorer, withStack(std::move(small))).growBest(growthLimits);
    return found;
  }

  // The first pass of the search gives the small modules, so they come for free. To tune the leaf
  // nodes takes the longest, so that is done only if the partition can become the best one.
  TwoLevelOptions withoutTuning;
  withoutTuning.tunesLeaves = false;
  LeafPartition twoLevel = m_twoLevel.optimize(withoutTuning);
  LeafPartition small;
  small.module = m_twoLevel.leafBlocks();
  small.numModules = small.module.empty() ? 0 : *std::max_element(small.module.begin(), small.module.end()) + 1;
  found.grown = HierarchyGrowth(m_scorer, withStack(std::move(small))).growBest(growthLimits);
  twoLevel = withoutLowestModules(found.grown, std::move(twoLevel));
  // Where large modules were found that moves alone do not find, tuning gains more than this, and
  // the hierarchy was grown with such moves
  if (!m_twoLevel.foundRegrouping() && twoLevel.codelength >= found.grown.codelength * (1.0 + maxTuningGain))
    return found;

  found.twoLevel = withStack(std::move(twoLevel));
  found.twoLevel.codelength = m_scorer.score(found.twoLevel.stack);
  m_tuner.tuneTwoLevel(found.twoLevel);
  HierarchyPartition grown = HierarchyGrowth(m_scorer, found.twoLevel).growBest(growthLimits);
  if (grown.isBetterThan(found.grown))
    found.grown = std::move(grown);
  return found;
}

// The lowest modules of a hierarchy to be grown. They are not the top ones, so they are found without
// a preferred number of modules, unless there are already fewer than that. Then no level above gets
// closer to it, and these are to be the top modules.
LeafPartition ColumnarHierarchy::findSmallModules()
{
  TwoLevelOptions options;
  options.maxPasses = 1;
  options.tunesLeaves = false;
  options.findsTopModules = false;
  LeafPartition small = m_twoLevel.optimize(options);
  if (small.numModules >= m_problem.targetTopModules())
    return small;
  options.findsTopModules = true;
  options.start = &small.module;
  LeafPartition fromSmall = m_twoLevel.optimize(options);
  options.start = nullptr;
  LeafPartition fromLeaves = m_twoLevel.optimize(options);
  if (fromLeaves.isBetterThan(fromSmall))
    return fromLeaves;
  return fromSmall;
}

// The better one of a two-level partition and what a grown hierarchy is without its lowest modules, if
// that has two levels. The hierarchy itself is kept as it is.
LeafPartition ColumnarHierarchy::withoutLowestModules(HierarchyPartition& grown, LeafPartition twoLevel) const
{
  const double codelength = grown.codelength;
  ColumnarStack::Attempt onlyLook(grown.stack);
  if (m_tuner.removeLowestModules(grown, twoLevel.codelength) && grown.stack.numLevels() == 2)
    twoLevel = { grown.stack.assign(0), grown.stack.size(1), grown.codelength };
  grown.codelength = codelength;
  return twoLevel;
}

// The codelength is not set, as one that a hierarchy is grown from has no use for it
HierarchyPartition ColumnarHierarchy::withStack(LeafPartition partition) const
{
  HierarchyPartition result;
  result.stack.bind(m_problem.leaves(), m_problem.flow());
  result.stack.setFlat(std::move(partition.module), partition.numModules);
  return result;
}

// ===================================================
// From a partition
// ===================================================

void ColumnarHierarchy::tuneBranches()
{
  // With two levels there is one branch, and the leaf nodes are tuned already
  if (m_partition.stack.numLevels() <= 2 || m_options.isNonRedundant || !canTuneBranches(m_problem))
    return;
  // The share of the codelength that a sweep has to gain for there to be another one
  constexpr double minSweepGain = 1e-5;
  const bool isShorter = editIfShorter(m_partition, m_scorer, [&](ColumnarStack& stack) { return infomap::tuneBranches(stack, m_problem, m_scorer.oneLevelCodelength() * minSweepGain); });
  if (isShorter)
    m_partition.leavesAreTuned = false;
}

void ColumnarHierarchy::improveGiven(bool isTwoLevel)
{
  RepairOptions options;
  options.isGiven = true;
  if (m_partition.stack.numLevels() == 2)
    HierarchyRepair(m_scorer, m_twoLevel.mover(), m_tuner).repair(m_partition, options);
  else
    refine(m_partition);
  if (isTwoLevel)
    return;

  // That keeps the number of levels, which can be the wrong one for the objective. So a new hierarchy
  // is grown from the lowest modules too.
  HierarchyPartition grown = grownFromLowestModules(m_partition);
  refine(grown);
  if (grown.isBetterThan(m_partition))
    m_partition = std::move(grown);
}

HierarchyPartition ColumnarHierarchy::grownFromLowestModules(const HierarchyPartition& partition) const
{
  LeafPartition lowest { partition.stack.assign(0), partition.stack.size(1), partition.codelength };
  if (partition.stack.numLevels() == 2) {
    // They are the top modules too. Smaller ones to grow from are found inside them.
    ColumnarStack stack = partition.stack;
    IdVector<int> each(lowest.numModules);
    std::iota(each.begin(), each.end(), 0);
    stack.pushLevel(std::move(each), lowest.numModules);
    LayerRefinement(m_scorer).rebuildLeafModules(stack);
    lowest.module = stack.assign(0);
    lowest.numModules = stack.size(1);
  }
  return HierarchyGrowth(m_scorer, withStack(std::move(lowest))).growBest({ 0 });
}

void ColumnarHierarchy::refine(HierarchyPartition& partition) const
{
  LayerRefinement(m_scorer).refine(partition, m_options.maxSweeps, m_options.minSweepGain);
  m_tuner.coarsenFully(partition, m_options.maxSweeps, true);
}

void ColumnarHierarchy::repair(bool searchesInModules)
{
  RepairOptions options;
  options.searchesInModules = searchesInModules;
  HierarchyRepair(m_scorer, m_twoLevel.mover(), m_tuner).repair(m_partition, options);
}

} // namespace infomap
