/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef BEST_OF_TRIALS_H_
#define BEST_OF_TRIALS_H_

#include "RunnerUpTrees.h"
#include "../network/ClusterMap.h"
#include "../output/PerLevelCodelength.h"

#include <atomic>
#include <limits>
#include <mutex>
#include <vector>

namespace infomap {

struct RunResult;
class ColumnarRun;
class PartitionSearch;

// A trial that is done. Its tree is still in the search that ran it.
struct FinishedTrial {
  unsigned int index = 0;
  double codelength = 0.0;
  std::vector<PerLevelStat> levels;
  ColumnarTrial columnar; // With --columnar
};

/**
 * Keeps the best one of the trials in the result of a run, whether they are run one by one or by
 * several threads. The columnar engine is told about every trial, as it remembers more trees.
 */
class BestOfTrials {
public:
  // `columnar` is null without --columnar. A run with one trial leaves its tree in the search, and
  // need not list it.
  BestOfTrials(RunResult& result, ColumnarRun* columnar, bool listsTree)
      : m_result(result), m_columnar(columnar), m_listsTree(listsTree) {}

  // Whether add() can need the tree of the trial. Without the lock, so that a thread can list its
  // tree before it takes that, and need not list one that cannot win. The best codelength only
  // moves down, but for ties, so an old one gives no wrong no.
  bool mayNeedTree(const FinishedTrial& trial) const;

  // Keep the trial if it is the best so far, and return whether it is. The tree in the search has
  // its children in flow order. `tree` is the list of it, or empty if it is not listed yet: a chain
  // of ties can have raised the best codelength since mayNeedTree() said no.
  bool add(const FinishedTrial& trial, PartitionSearch& search, NodePaths tree = {});

private:
  std::mutex m_mutex;
  RunResult& m_result;
  ColumnarRun* m_columnar;
  bool m_listsTree;
  // The codelength of the best trial, to read without the lock
  std::atomic<double> m_bestCodelength { std::numeric_limits<double>::infinity() };
};

// The path to each leaf node of the tree, by state id and in the order of the tree
NodePaths leafPaths(PartitionSearch& search);

} // namespace infomap

#endif // BEST_OF_TRIALS_H_
