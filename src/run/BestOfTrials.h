/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef BEST_OF_TRIALS_H_
#define BEST_OF_TRIALS_H_

#include "../network/InitialPartition.h"

#include <atomic>
#include <limits>
#include <mutex>

namespace infomap {

struct RunResult;
class PartitionTree;
class TrialSearch;
struct FinishedTrial;

/**
 * Keeps the best one of the trials in the result of a run, whether they are run one by one or by
 * several threads. The search of each trial is told how it went, as an engine can remember more trees.
 */
class BestOfTrials {
public:
  // A run with one trial leaves its tree in the search, and need not list it
  BestOfTrials(RunResult& result, bool listsTree) : m_result(result), m_listsTree(listsTree) {}

  // Whether add() can need the tree of the trial. Without the lock, so that a thread can list its
  // tree before it takes that, and need not list one that cannot win. The best codelength only
  // moves down, but for ties, so an old one gives no wrong no.
  bool mayNeedTree(const FinishedTrial& trial, const TrialSearch& search) const;

  // Keep the trial if it is the best so far, and return whether it is. The partition has
  // its children in flow order. `tree` is the list of it, or empty if it is not listed yet: a chain
  // of ties can have raised the best codelength since mayNeedTree() said no.
  bool add(const FinishedTrial& trial, TrialSearch& search, PartitionTree& partition, NodePaths tree = {});

private:
  std::mutex m_mutex;
  RunResult& m_result;
  bool m_listsTree;
  // The codelength of the best trial, to read without the lock
  std::atomic<double> m_bestCodelength { std::numeric_limits<double>::infinity() };
};

// The path to each leaf node of the tree, by state id and in the order of the tree
NodePaths leafPaths(PartitionTree& partition);

} // namespace infomap

#endif // BEST_OF_TRIALS_H_
