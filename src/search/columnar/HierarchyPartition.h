/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef HIERARCHYPARTITION_H_
#define HIERARCHYPARTITION_H_

#include "LeafPartition.h"
#include "../../core/columnar/ColumnarStack.h"

#include <limits>
#include <utility>

namespace infomap {

// The leaf nodes in a hierarchy of modules, and what the objective says of it
struct HierarchyPartition {
  ColumnarStack stack;
  double codelength = std::numeric_limits<double>::infinity();
  // Whether no leaf node belongs better in another one of the lowest modules. A new search for those
  // modules, inside the modules above them, then finds the same.
  bool leavesAreTuned = false;

  bool isBetterThan(const HierarchyPartition& other) const { return codelength < other.codelength - minImprovement; }
};

/**
 * Edit the stack, and undo that unless the codelength gets shorter.
 * @param scorer has score(stack)
 * @param edit is called with the stack, and returns whether it changed anything
 * @return whether the edit was kept
 */
template <typename Scorer, typename Edit>
bool editIfShorter(HierarchyPartition& partition, Scorer& scorer, Edit&& edit)
{
  ColumnarStack::Attempt attempt(partition.stack);
  if (!std::forward<Edit>(edit)(partition.stack))
    return false;
  const double codelength = scorer.score(partition.stack);
  if (codelength >= partition.codelength - minImprovement)
    return false;
  attempt.keep();
  partition.codelength = codelength;
  return true;
}

} // namespace infomap

#endif // HIERARCHYPARTITION_H_
