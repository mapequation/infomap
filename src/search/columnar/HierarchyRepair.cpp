/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "HierarchyRepair.h"
#include "ColumnarProblem.h"
#include "HierarchyTuner.h"
#include "LeafPartition.h"
#include "ModulePieces.h"
#include "ModuleSplit.h"
#include "PieceMover.h"
#include "StackScorer.h"
#include "../../core/IdVector.h"

#include <algorithm>

namespace infomap {

namespace {

  // The share of the codelength that a round has to gain for there to be another one
  constexpr double minRoundGain = 1e-5;
  constexpr int maxNumRounds = 100;

  // A module with this share of the leaf nodes is not searched if there are others. The search has
  // ended in it, and to search inside it would be to do all that again.
  constexpr double wholeNetworkShare = 0.95;

  // The share of the codelength that a search inside the modules has to gain for another one to be
  // made. More if they all start in one module, as the search is faster there and finds a little more
  // each time.
  constexpr double minSearchGain = 1e-4;
  constexpr double minSearchGainInOneModule = 5e-4;

  ModuleSplit::Options splitOptionsFor(const ColumnarStack& stack, bool searchesInModules)
  {
    ModuleSplit::Options options;
    options.searches = searchesInModules;
    options.minGain = minSearchGain;
    if (stack.size(1) == 1) {
      // Then it is no partition that a search ended in, but what is left when all were worse. The
      // small groups that can leave it come from the first pass.
      options.maxPasses = 1;
      options.minGain = minSearchGainInOneModule;
      return options;
    }
    IdVector<int> moduleSize(stack.size(1), 0);
    for (const int module : stack.assign(0))
      ++moduleSize[module];
    const double wholeNetwork = wholeNetworkShare * stack.size(0);
    if (*std::max_element(moduleSize.begin(), moduleSize.end()) >= wholeNetwork)
      options.leavesToSkip = wholeNetwork;
    return options;
  }

} // namespace

void HierarchyRepair::repair(HierarchyPartition& partition, const RepairOptions& options) const
{
  if (partition.stack.numLevels() == 2)
    repairTwoLevel(partition, options);
  else
    repairHierarchy(partition, options);
}

// Rounds of tuning the leaf nodes, merging modules and splitting them. The first round begins with
// the split.
//
// When a round gives hardly anything, the corrections are asked once for modules that leaf nodes can
// move to. Not before: that can put a state node alone in the main module of its physical node, and
// then the modules that they came from no longer have the node in common, which can be what would have
// made them merge.
void HierarchyRepair::repairTwoLevel(HierarchyPartition& partition, const RepairOptions& options) const
{
  const ColumnarProblem& problem = m_scorer.problem();
  ModuleSplit split(m_scorer, m_mover, splitOptionsFor(partition.stack, options.searchesInModules));
  const PieceMover pieceMover(m_scorer, m_mover);
  // A new search is worth it only if something has changed since the last one that gave nothing
  bool searches = true;
  const auto splitModules = [&] {
    const ModulePieces groups = piecesWithSameAttribute(partition.stack, problem);
    searches = (groups.size() > 0 && pieceMover.improve(partition, 0, groups)) || split.improve(partition, 0, searches);
  };
  const auto mergeModules = [&] {
    const double before = partition.codelength;
    m_tuner.coarsenFully(partition, HierarchyTuner::noLimit, options.isGiven);
    searches = searches || partition.codelength < before - minImprovement;
  };

  const double start = partition.codelength;
  splitModules();
  const double minGain = std::max(minImprovement, minRoundGain * partition.codelength);
  const bool canAskCorrections = problem.hasProposingCorrections();
  bool hasStalled = false;
  if (canAskCorrections && start - partition.codelength < minGain) {
    mergeModules();
    hasStalled = start - partition.codelength < minGain;
  }
  for (int round = 0; round < maxNumRounds; ++round) {
    const bool asksCorrections = hasStalled;
    const double before = partition.codelength;
    const bool isTuned = m_tuner.tuneLeaves(partition, asksCorrections);
    const double tuned = partition.codelength;
    if (asksCorrections && before - tuned < minGain)
      return;
    searches = searches || isTuned;
    mergeModules();
    splitModules();
    if (asksCorrections && tuned - partition.codelength < minGain)
      return;
    hasStalled = before - partition.codelength < minGain;
    if (hasStalled && !canAskCorrections)
      return;
  }
}

void HierarchyRepair::repairHierarchy(HierarchyPartition& partition, const RepairOptions& options) const
{
  ModuleSplit::Options splitOptions;
  splitOptions.searches = options.searchesInModules;
  ModuleSplit split(m_scorer, m_mover, splitOptions);
  // A split of a level that gave nothing gives nothing again until something else has changed
  IdVector<char> isDue(partition.stack.topLevel(), 1);
  bool isImproved = true;
  while (isImproved) {
    m_scorer.problem().pollInterrupt();
    isImproved = m_tuner.coarsen(partition, options.isGiven);
    if (isImproved)
      std::fill(isDue.begin(), isDue.end(), 1);
    for (int k = 0; k < partition.stack.topLevel(); ++k) {
      if (!isDue[k])
        continue;
      const bool hasPieces = partition.stack.size(k + 1) < partition.stack.size(k);
      const bool isSplit = hasPieces && split.improve(partition, k);
      if (isSplit)
        std::fill(isDue.begin(), isDue.end(), 1);
      else
        isDue[k] = 0;
      isImproved = isImproved || isSplit;
    }
  }
}

} // namespace infomap
