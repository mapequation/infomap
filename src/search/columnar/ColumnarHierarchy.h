/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARHIERARCHY_H_
#define COLUMNARHIERARCHY_H_

#include "ColumnarProblem.h"
#include "ColumnarTwoLevel.h"
#include "HierarchyPartition.h"
#include "HierarchyTuner.h"
#include "StackScorer.h"

#include <cstdint>
#include <initializer_list>
#include <vector>

namespace infomap {

struct HierarchyOptions {
  bool isNonRedundant = false; // Whether the objective is the non-redundant map equation
  int maxSweeps = HierarchyTuner::noLimit; // In the refinement, and rounds in the tuning after it
  // The share of the codelength that a sweep of the refinement has to gain for there to be another
  // one. A much smaller one takes longer, and gains next to nothing.
  double minSweepGain = 5e-3;
};

// What to do with a hierarchy that is worse than one module when it has been grown. It has grown
// from the wrong modules, and the refinement seldom gets it far below one module.
enum class WorseThanOneModule : std::uint8_t { refine,
                                               giveUp,
                                               giveUpAfterSweeps }; // If it is so after them too

struct TrialOptions {
  // Whether to look for the best two-level partition first, and grow a hierarchy from that too. A
  // hierarchy that is grown from small modules can miss it.
  bool isFlatFirst = false;
  WorseThanOneModule worseThanOneModule = WorseThanOneModule::refine;
};

/**
 * The columnar search for a hierarchy of modules. It holds the partition that the search is at.
 *
 * A trial grows hierarchies from small modules (HierarchyGrowth), refines the best one
 * (LayerRefinement), and tunes the lowest and the top modules (HierarchyTuner). The best partition
 * of a run is then repaired (HierarchyRepair).
 */
class ColumnarHierarchy {
public:
  explicit ColumnarHierarchy(ColumnarProblem problem, const HierarchyOptions& options = {});
  // Its parts refer to each other
  ColumnarHierarchy(const ColumnarHierarchy&) = delete;
  ColumnarHierarchy& operator=(const ColumnarHierarchy&) = delete;

  const ColumnarProblem& problem() const { return m_problem; }
  const StackScorer& scorer() const { return m_scorer; }
  ColumnarTwoLevel& twoLevel() { return m_twoLevel; }
  const ColumnarTwoLevel& twoLevel() const { return m_twoLevel; }

  const ColumnarStack& stack() const { return m_partition.stack; }
  double codelength() const { return m_partition.codelength; }

  // Start from a partition, given as ColumnarStack::setFromLeafPaths() takes it. False, and no
  // change, if the leaf nodes are not all at the same depth.
  bool setPartition(const std::vector<std::vector<int>>& leafPaths);

  // Search for the best partition, whatever partition there is

  void optimize(const TrialOptions& options);
  // With one search inside the modules instead of a full refinement
  void optimizeFast(const TrialOptions& options);
  void optimizeTwoLevel();

  // Go on from the partition there is

  // Move nodes and modules between the branches of a hierarchy of more than two levels, where the
  // objective allows it
  void tuneBranches();

  // One that comes from outside the search. It decides where the search starts and how large the
  // modules are, but not how many levels there are, unless two are asked for.
  void improveGiven(bool isTwoLevel);
  // The result of a search
  void repair(bool searchesInModules);

private:
  // What a trial goes on from
  struct Candidates {
    HierarchyPartition grown;
    HierarchyPartition twoLevel; // With an infinite codelength if there is none
  };

  Candidates findCandidates(std::initializer_list<unsigned int> growthLimits, bool isFlatFirst);
  LeafPartition findSmallModules();
  LeafPartition withoutLowestModules(HierarchyPartition& grown, LeafPartition twoLevel) const;
  HierarchyPartition withStack(LeafPartition partition) const;
  bool isWorseThanOneModule(const HierarchyPartition& partition) const { return partition.codelength > m_scorer.oneLevelCodelength(); }
  HierarchyPartition grownFromLowestModules(const HierarchyPartition& partition) const;
  void refine(HierarchyPartition& partition) const;

  ColumnarProblem m_problem;
  HierarchyOptions m_options;
  ColumnarTwoLevel m_twoLevel;
  StackScorer m_scorer;
  HierarchyTuner m_tuner;
  HierarchyPartition m_partition;
};

} // namespace infomap

#endif // COLUMNARHIERARCHY_H_
