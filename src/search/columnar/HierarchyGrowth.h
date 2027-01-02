/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef HIERARCHYGROWTH_H_
#define HIERARCHYGROWTH_H_

#include "ColumnarTwoLevel.h"
#include "HierarchyPartition.h"
#include "LeafPartition.h"
#include "../../core/columnar/ColumnarStack.h"

#include <initializer_list>
#include <memory>
#include <utility>

namespace infomap {

class StackScorer;

/**
 * Grows a hierarchy from its lowest modules: it searches for modules of the top modules, puts them on
 * top, and goes on as long as the codelength gets shorter.
 *
 * With a number of top modules to steer to, it stops before there are fewer, and then looks for a
 * last level as close to that number as it pays.
 */
class HierarchyGrowth {
public:
  // `bottom` has one level of modules
  HierarchyGrowth(const StackScorer& scorer, HierarchyPartition bottom) : m_scorer(scorer), m_bottom(std::move(bottom)) {}

  /**
   * Grow one hierarchy for each of the limits and return the best one. The bottom can not be used
   * after this.
   * @param maxPasses the most passes in the search for each level, or 0 for no limit. With a limit
   * the levels are finer, and there are more of them.
   */
  HierarchyPartition growBest(std::initializer_list<unsigned int> maxPasses);

private:
  HierarchyPartition grow(HierarchyPartition partition, unsigned int maxPasses);
  LeafPartition searchAbove(const ColumnarStack& stack, unsigned int maxPasses);
  void addLevelNearTarget(ColumnarStack& stack, int target, const LeafPartition& tooFew) const;

  const StackScorer& m_scorer;
  HierarchyPartition m_bottom;
  // All searches for the second level begin the same way, so the first pass is made once
  bool m_sharesFirstPass = false;
  std::shared_ptr<const ColumnarTwoLevel::FirstPass> m_firstPass;
};

} // namespace infomap

#endif // HIERARCHYGROWTH_H_
