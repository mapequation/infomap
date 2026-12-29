/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef HIERARCHYTUNER_H_
#define HIERARCHYTUNER_H_

#include "HierarchyPartition.h"
#include "PieceMover.h"

#include <limits>

namespace infomap {

class ColumnarProblem;
class StackScorer;
class UnitMover;

/**
 * Improves the lowest modules and the top modules of a hierarchy that has been searched for. Each
 * step is kept only if the codelength gets shorter, and is done without a new search inside the
 * modules, so this is fast.
 */
class HierarchyTuner {
public:
  static constexpr int noLimit = std::numeric_limits<int>::max();

  // The mover is one for the leaf nodes of the problem
  HierarchyTuner(const StackScorer& scorer, UnitMover& mover);

  // Merge the lowest modules, and search for new top modules. Returns whether the codelength got
  // shorter. `isGiven` tells that the lowest modules come from outside the search.
  bool coarsen(HierarchyPartition& partition, bool isGiven = false) const;
  // The same until it gives no more
  void coarsenFully(HierarchyPartition& partition, int maxRounds = noLimit, bool isGiven = false) const;

  // Move leaf nodes one by one between the lowest modules. If the corrections are asked for modules
  // to move to, they can take a group of leaf nodes apart that a merge would have kept together.
  bool tuneLeaves(HierarchyPartition& partition, bool asksCorrections = false) const;

  // For a two-level partition with tuned leaf nodes: move groups of leaf nodes with an attribute in
  // common and merge modules, tuning the leaf nodes after each time it helps
  void tuneModules(HierarchyPartition& partition) const;
  // The same for one with leaf nodes that have not been tuned
  void tuneTwoLevel(HierarchyPartition& partition) const;

  /**
   * Remove the lowest modules, so that the leaf nodes are in the modules above them, as long as that
   * makes the codelength shorter.
   *
   * No other step finds this. The modules are made from single leaf nodes, inside the module above
   * them, and such a search stops at small modules when no two of them gain from a merge, also where
   * none at all would be best.
   * @return whether the codelength got shorter than the one given. If not the partition is as it was.
   */
  bool removeLowestModules(HierarchyPartition& partition, double codelengthToBeat) const;
  // The same if it gets better than one module, and tune what is left if that has two levels
  void removeLowestModulesAndTune(HierarchyPartition& partition) const;

private:
  const StackScorer& m_scorer;
  const ColumnarProblem& m_problem;
  UnitMover& m_mover;
  PieceMover m_pieceMover;
};

} // namespace infomap

#endif // HIERARCHYTUNER_H_
