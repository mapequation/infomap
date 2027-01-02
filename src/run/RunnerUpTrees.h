/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUNNER_UP_TREES_H_
#define RUNNER_UP_TREES_H_

#include "../network/InitialPartition.h"

#include <functional>
#include <limits>

namespace infomap {

struct RunResult;

// A trial of the columnar search that is done
struct ColumnarTrial {
  unsigned int index = 0;
  double codelength = 0.0;
  double codelengthIfDissolved = 0.0; // Without the modules that do not pay for their codebook
  double oneLevelCodelength = -1.0; // Negative if it did not compare with one module
  bool isDeep = false; // More than two levels
};

/**
 * Two trees that are not the best one of the trials, but can become it when they are improved:
 *
 *  - the best one of more than two levels. When the best tree has two, there can be more to repair
 *    in this one.
 *  - the runner-up, which is the one that gets the shortest codelength when modules are dissolved.
 *
 * Which trees they are does not depend on the order in which the trials are done.
 */
class RunnerUpTrees {
public:
  struct Candidate {
    NodePaths tree; // Empty if it is not needed
    double codelength = std::numeric_limits<double>::max();
    unsigned int trialIndex = std::numeric_limits<unsigned int>::max();
  };

  RunnerUpTrees(bool keepsDeepTree, bool keepsRunnerUp) : m_keepsDeepTree(keepsDeepTree), m_keepsRunnerUp(keepsRunnerUp) {}

  bool keepsDeepTree() const noexcept { return m_keepsDeepTree; }
  bool keepsRunnerUp() const noexcept { return m_keepsRunnerUp; }

  // Whether the tree of a trial can be needed when it is not the best one
  bool mayKeep(const ColumnarTrial& trial) const noexcept { return m_keepsRunnerUp || trial.isDeep; }

  // `result` is that of the trials before this one. `tree` makes the list of the tree of the trial.
  void add(const ColumnarTrial& trial, bool isBest, RunResult& result, const std::function<NodePaths()>& tree);

  Candidate& deepTree() noexcept { return m_deepTree; }
  // Its codelength is the one it gets when modules are dissolved
  Candidate& runnerUp() noexcept { return m_runnerUp; }
  // Whether the runner-up gets shorter than the best tree of the trials when both are dissolved
  bool runnerUpPassesBest() const;

private:
  bool claimRunnerUp(unsigned int trialIndex, double codelengthIfDissolved, double bestCodelength);

  bool m_keepsDeepTree;
  bool m_keepsRunnerUp;
  Candidate m_deepTree;
  Candidate m_runnerUp;
  double m_bestIfDissolved = std::numeric_limits<double>::max();
};

} // namespace infomap

#endif // RUNNER_UP_TREES_H_
