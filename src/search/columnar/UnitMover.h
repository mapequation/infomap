/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef UNITMOVER_H_
#define UNITMOVER_H_

#include "ColumnarMoveLoop.h"
#include "LeafPartition.h"
#include "ModulePartition.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/IdVector.h"
#include "../../objective/columnar/ColumnarCorrection.h"

#include <utility>

namespace infomap {

class ColumnarProblem;

// The leaf nodes in groups, as the units of a level
struct LeafGroups {
  ColumnarLevel level;
  IdVector<int> leafToGroup;
};

/**
 * Improves partitions with the move loop, where what moves is a leaf node or a group of them.
 *
 * It keeps the corrections up to date with what the units are. The units are lent, and must stay as
 * they are until others are chosen.
 */
class UnitMover {
public:
  explicit UnitMover(const ColumnarProblem& problem);

  // Whether the modules are to be top modules, which some corrections have a cost for
  void setFindsTopModules(bool findsTopModules) { m_findsTopModules = findsTopModules; }

  void useLeaves();
  void useGroups(const LeafGroups& groups) { useGroups(groups.level, groups.leafToGroup); }
  void useGroups(const ColumnarLevel& groups, const IdVector<int>& leafToGroup);
  // Modules that are to be put in modules of modules. No correction depends on that.
  void useModules(const ColumnarLevel& modules);

  // Move the units, starting from these modules, or each in its own if null. Returns the module of
  // each unit, with numbers below the number of units.
  const IdVector<int>& move(const IdVector<int>* start, const MoveLoopOptions& options = {});
  // The same for leaf nodes or groups, as a partition of the leaf nodes
  LeafPartition improve(const IdVector<int>* start, const MoveLoopOptions& options = {});

  // Free what the last move left. The next one makes it again.
  void releaseBuffers();
  // Take the partition of the units after a move, when it is not to be asked for again
  ModulePartition takePartition() { return std::exchange(m_partition, ModulePartition()); }

  // The partition of the units after a move
  const ModulePartition& partition() const { return m_partition; }
  ColumnarLevel aggregate() const { return m_partition.aggregate(*m_units, m_problem); }

  // Whether a correction takes part when groups are moved
  bool correctsGroups() const;

private:
  bool takesPart(const ColumnarCorrection& correction) const { return correction.inMoveLoop(m_findsTopModules); }

  const ColumnarProblem& m_problem;
  bool m_findsTopModules = true;
  const ColumnarLevel* m_units;
  const IdVector<int>* m_leafToGroup = nullptr; // Null if the units are not groups
  IdVector<ColumnarCorrection*> m_corrections; // Those that take part with these units
  ModulePartition m_partition;
  ColumnarMoveLoop m_moveLoop;
  double m_correctionSum = 0.0; // For the partition
};

} // namespace infomap

#endif // UNITMOVER_H_
