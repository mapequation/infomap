/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RegroupLadder.h"
#include "ColumnarMoveLoop.h"
#include "ColumnarProblem.h"
#include "ColumnarTwoLevel.h"
#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../core/IdVector.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace infomap {

namespace {

  // A partition with fewer modules has too few to climb from
  constexpr int minNumModules = 64;
  // The share of the codelength that the climb from the modules has to gain to show that the climb
  // from the finest groups pays
  constexpr double minGain = 1e-3;
  // Coarser starts seldom help after this many in a row that did not
  constexpr int maxNumRejected = 2;
  constexpr int maxNumRungs = 64;
  // The share of the flow in the largest module of a collapsed partition. It is not the share of the
  // nodes, as those that are left outside can be many but have hardly any flow.
  constexpr double collapsedShare = 0.9;

} // namespace

bool RegroupLadder::improve(LeafPartition& best, const LeafGroups& finest)
{
  bool pays = best.numModules < minNumModules;
  if (!pays) {
    // Only a test, so that a search with nothing to gain goes on as it was
    LeafPartition trial = best;
    const LeafGroups modules { m_problem.flow().aggregate(m_problem.leaves(), best.module, best.numModules), best.module };
    pays = climb(trial, modules) > minGain * best.codelength;
  }
  if (pays)
    climb(best, finest);
  m_mover.useLeaves();
  return pays;
}

// Returns the sum of what each partition that was accepted gained
double RegroupLadder::climb(LeafPartition& best, const LeafGroups& base)
{
  // The groups that move are the same on each rung, so that those that ended up in the wrong place
  // can be sorted out one by one. They do not leave for modules of their own, which would only bring
  // back the finer partitions of the rungs below.
  MoveLoopOptions onlySort;
  onlySort.usesEmptyModules = false;

  double gained = 0.0;
  int numRejected = 0;
  ColumnarLevel above; // The level of the rung, from the second on
  IdVector<int> unitOfGroup(base.level.n); // The unit on that level that each group is in
  std::iota(unitOfGroup.begin(), unitOfGroup.end(), 0);
  m_mover.useGroups(base);
  for (int rung = 0; rung < maxNumRungs; ++rung) {
    m_problem.pollInterrupt();
    const ColumnarLevel& units = rung == 0 ? base.level : above;
    const LeafPartition clusters = clusterByFlow(units);
    if (clusters.numModules <= 1 || clusters.numModules >= units.n)
      break;
    unitOfGroup = valuesAt(clusters.module, unitOfGroup);
    LeafPartition candidate = m_mover.improve(&unitOfGroup, onlySort);
    double toBeat = best.codelength;
    if (rung == 0 && !candidate.isBetterThan(best)) {
      toBeat = tuneLeavesOf(candidate, best);
      m_mover.useGroups(base);
    }
    if (candidate.codelength < m_bestNotCollapsed.codelength && !isCollapsed(candidate, m_problem.leaves()))
      m_bestNotCollapsed = candidate;
    if (candidate.codelength < toBeat - minImprovement) {
      gained += toBeat - candidate.codelength;
      best = std::move(candidate);
      numRejected = 0;
    } else if (++numRejected == maxNumRejected) {
      break;
    }
    above = m_problem.flow().aggregate(units, clusters.module, clusters.numModules);
  }
  return gained;
}

// The flow of a unit is taken to be its enter flow, as in a search of modules of modules. With the
// flow it has, this would be the same search as the one that made the units and end where that did.
LeafPartition RegroupLadder::clusterByFlow(ColumnarLevel units) const
{
  const ColumnarProblem problem = m_problem.ofModules(std::move(units));
  TwoLevelOptions options;
  options.tunesLeaves = false;
  return ColumnarTwoLevel(problem).optimize(options);
}

// Give a candidate that is behind another chance, with one sweep over the leaf nodes, as its groups
// can have nodes that belong elsewhere. If that puts it ahead, the best partition gets a sweep too,
// to compare like with like. Returns the codelength that the candidate has to beat.
double RegroupLadder::tuneLeavesOf(LeafPartition& candidate, const LeafPartition& best)
{
  MoveLoopOptions oneSweep;
  oneSweep.maxSweeps = 1;
  m_mover.useLeaves();
  LeafPartition swept = m_mover.improve(&candidate.module, oneSweep);
  if (swept.codelength >= candidate.codelength)
    return best.codelength;
  candidate = std::move(swept);
  if (!candidate.isBetterThan(best))
    return best.codelength;
  if (m_sweptFrom != best.codelength) {
    m_sweptFrom = best.codelength;
    m_sweptCodelength = std::min(best.codelength, m_mover.improve(&best.module, oneSweep).codelength);
  }
  return m_sweptCodelength;
}

bool RegroupLadder::isCollapsed(const LeafPartition& partition, const ColumnarLevel& leaves)
{
  IdVector<double> moduleFlow(partition.numModules, 0.0);
  double total = 0.0;
  for (int leaf = 0; leaf < leaves.n; ++leaf) {
    moduleFlow[partition.module[leaf]] += leaves.flow[leaf];
    total += leaves.flow[leaf];
  }
  return total > 0.0 && *std::max_element(moduleFlow.begin(), moduleFlow.end()) / total >= collapsedShare;
}

} // namespace infomap
