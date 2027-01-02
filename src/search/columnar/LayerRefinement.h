/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LAYERREFINEMENT_H_
#define LAYERREFINEMENT_H_

#include "HierarchyPartition.h"
#include "LeafPartition.h"
#include "StackScorer.h"
#include "../../core/columnar/ColumnarStack.h"
#include "../../core/IdVector.h"

#include <cstdint>
#include <unordered_set>

namespace infomap {

class ColumnarProblem;

/**
 * Improves the modules between the leaf nodes and the top modules, one level at a time.
 *
 * To refine level k + 1 is to search for new modules of the units of level k inside each module of
 * level k + 2, their grandparent. What is inside a grandparent does not matter to the codelength
 * outside it, so each of them gets the new modules only if they are better there.
 */
class LayerRefinement {
public:
  explicit LayerRefinement(const StackScorer& scorer) : m_problem(scorer.problem()), m_scores(scorer) {}

  // Refine the levels in sweeps, from the lowest one, until a sweep makes the codelength shorter by
  // less than this share of what it was at first
  void refine(HierarchyPartition& partition, int maxSweeps, double minSweepGain);

  // Refine level k + 1. Returns whether the codelength got shorter. If not the partition is as it was.
  bool refineLevelAbove(HierarchyPartition& partition, int k, bool isFirstSweep = true);

  // Take the new lowest modules in each grandparent whether or not they are better
  void rebuildLeafModules(ColumnarStack& stack) const;

private:
  // New modules for the units of a level
  struct NewModules {
    IdVector<int> moduleOfUnit;
    IdVector<int> parent;

    int size() const { return static_cast<int>(parent.size()); }
    // Add these modules for some of the units
    void add(const IdVector<int>& units, const LeafPartition& modulesOfUnits, int parentOfModules);
  };
  using Hashes = IdVector<std::uint64_t>;

  bool regroupUnits(ColumnarStack& stack, int k, bool isFirstSweep);
  NewModules searchInGrandparents(const ColumnarStack& stack, int k, bool isFirstSweep, const Hashes& content) const;
  LeafPartition searchIn(const ColumnarStack& stack, int k, int grandparent, const IdVector<int>& units, bool isFirstSweep, IdVector<int>& localId) const;

  const ColumnarProblem& m_problem;
  StackScoreCache m_scores;
  // For each level what the grandparents had in them when they were refined last, as hashes. If one
  // has the same again it is not searched.
  IdVector<std::unordered_set<std::uint64_t>> m_searched;
};

} // namespace infomap

#endif // LAYERREFINEMENT_H_
