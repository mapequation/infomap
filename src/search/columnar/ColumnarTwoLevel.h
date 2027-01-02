/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARTWOLEVEL_H_
#define COLUMNARTWOLEVEL_H_

#include "LeafPartition.h"
#include "ModulePartition.h"
#include "UnitMover.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/IdVector.h"

#include <memory>

namespace infomap {

class ColumnarProblem;

struct TwoLevelOptions {
  // The most times that units are moved, first leaf nodes and then the modules of the time before,
  // or 0 for no limit. With a limit the modules are smaller, as building blocks for a hierarchy.
  unsigned int maxPasses = 0;
  // Whether the leaf nodes are moved between the modules in the end, and at most how many times. 0
  // is no limit.
  bool tunesLeaves = true;
  int maxTunePasses = 0;
  // The modules that the leaf nodes start in, or null for one each
  const IdVector<int>* start = nullptr;
  // False if the result is the bottom of a hierarchy
  bool findsTopModules = true;
};

/**
 * The search for the best partition of a network into modules.
 *
 * It moves leaf nodes between modules, then the modules that this gave between larger ones, and so
 * on until it gives no more. Then it goes back: it moves smaller units between the final modules,
 * and in the end the leaf nodes. With a correction for an attribute of the nodes it also looks for
 * large modules in the flow (RegroupLadder).
 */
class ColumnarTwoLevel {
public:
  explicit ColumnarTwoLevel(const ColumnarProblem& problem) : m_problem(problem), m_mover(problem) {}

  LeafPartition optimize(const TwoLevelOptions& options = {});

  // The modules after the first pass of the last search, the smallest parts that larger modules are
  // made of
  const IdVector<int>& leafBlocks() const { return m_leafBlocks; }

  // Whether large modules were found that the moves alone did not find. It tells that this is a
  // network where the search easily ends in a bad partition.
  bool foundRegrouping() const { return m_foundRegrouping; }

  // For other steps that move units of the same problem
  UnitMover& mover() { return m_mover; }

  // The first pass over the leaf nodes, the slowest part of a search. Another search of the same
  // problem with the same seed can start after it.
  struct FirstPass {
    LeafPartition blocks;
    ModulePartition partition;
    unsigned long seed;
    bool findsTopModules;
  };
  void keepFirstPass() { m_keepsFirstPass = true; }
  void dropFirstPass() { m_firstPass = nullptr; }
  std::shared_ptr<const FirstPass> firstPass() const { return m_firstPass; } // Null if not kept
  // Use it in the next search. Ignored if it is null or of another problem.
  void startAfter(std::shared_ptr<const FirstPass> firstPass);

private:
  LeafPartition search(const TwoLevelOptions& options);
  LeafPartition moveLeaves(const TwoLevelOptions& options, ColumnarLevel& modules);
  IdVector<LeafGroups> moveModules(LeafPartition& best, ColumnarLevel modules, unsigned int maxPasses);
  void moveSmallerGroups(LeafPartition& best, const IdVector<LeafGroups>& groups);
  LeafPartition tuneLeaves(LeafPartition best, int maxPasses);

  const ColumnarProblem& m_problem;
  UnitMover m_mover;
  IdVector<int> m_leafBlocks;
  bool m_foundRegrouping = false;

  bool m_keepsFirstPass = false;
  std::shared_ptr<const FirstPass> m_firstPass; // Of this search
  std::shared_ptr<const FirstPass> m_startAfter; // Of another one
};

} // namespace infomap

#endif // COLUMNARTWOLEVEL_H_
