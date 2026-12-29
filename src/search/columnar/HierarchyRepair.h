/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef HIERARCHYREPAIR_H_
#define HIERARCHYREPAIR_H_

#include "HierarchyPartition.h"

namespace infomap {

class HierarchyTuner;
class StackScorer;
class UnitMover;

struct RepairOptions {
  // Whether to search for modules inside the modules, which takes most of the time. If not, only
  // groups of leaf nodes with an attribute in common are used.
  bool searchesInModules = true;
  // Whether the partition comes from outside the search. Then a merge of modules can pay also
  // without a correction for an attribute.
  bool isGiven = false;
};

/**
 * Splits modules that should not have been merged. This is too slow for every trial, so it is done
 * once, with the best partition of a run or one that the user has given.
 *
 * It takes turns with the steps of the HierarchyTuner as long as it gives anything, and each step is
 * kept only if the codelength gets shorter.
 */
class HierarchyRepair {
public:
  HierarchyRepair(const StackScorer& scorer, UnitMover& mover, const HierarchyTuner& tuner) : m_scorer(scorer), m_mover(mover), m_tuner(tuner) {}

  void repair(HierarchyPartition& partition, const RepairOptions& options) const;

private:
  void repairTwoLevel(HierarchyPartition& partition, const RepairOptions& options) const;
  void repairHierarchy(HierarchyPartition& partition, const RepairOptions& options) const;

  const StackScorer& m_scorer;
  UnitMover& m_mover;
  const HierarchyTuner& m_tuner;
};

} // namespace infomap

#endif // HIERARCHYREPAIR_H_
