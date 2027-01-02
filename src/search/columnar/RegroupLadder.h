/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef REGROUPLADDER_H_
#define REGROUPLADDER_H_

#include "LeafPartition.h"
#include "UnitMover.h"
#include "../../core/columnar/ColumnarLevel.h"

#include <limits>

namespace infomap {

class ColumnarProblem;

/**
 * Finds large modules that pay only as a whole, for a search with a correction for an attribute of
 * the nodes.
 *
 * What such a correction gives for nodes with an attribute in common grows faster than the module.
 * So the best partition can have a hundred groups of nodes in one module, while each merge of two of
 * them makes the codelength longer. A search that moves one group at a time then ends either in
 * fragments or with nearly all nodes in one module.
 *
 * The large modules can be seen in the flow alone. So the groups are clustered without corrections,
 * and the result is where a move loop with all corrections starts. Then the modules are clustered
 * in the same way, which gives a coarser start, and so on up the ladder.
 */
class RegroupLadder {
public:
  RegroupLadder(const ColumnarProblem& problem, UnitMover& mover) : m_problem(problem), m_mover(mover) {}

  /**
   * Improve the best partition so far.
   * @param finest the smallest groups to start from
   * @return whether these were used. They are only if the modules of the best partition, which is
   * much faster to climb from, show that there is something to gain.
   */
  bool improve(LeafPartition& best, const LeafGroups& finest);

  // The best partition that was seen without a collapsed module. It can have a longer codelength
  // than the best one, and has no nodes if there was none.
  const LeafPartition& bestNotCollapsed() const { return m_bestNotCollapsed; }
  // Whether nearly all flow is in one module
  static bool isCollapsed(const LeafPartition& partition, const ColumnarLevel& leaves);

private:
  double climb(LeafPartition& best, const LeafGroups& base);
  LeafPartition clusterByFlow(ColumnarLevel units) const;
  double tuneLeavesOf(LeafPartition& candidate, const LeafPartition& best);

  const ColumnarProblem& m_problem;
  UnitMover& m_mover;
  LeafPartition m_bestNotCollapsed;
  // What a sweep over the leaf nodes makes of the best partition, which is known by its codelength
  double m_sweptCodelength = 0.0;
  double m_sweptFrom = std::numeric_limits<double>::infinity();
};

} // namespace infomap

#endif // REGROUPLADDER_H_
