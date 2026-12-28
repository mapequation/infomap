/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNAR_RUN_H_
#define COLUMNAR_RUN_H_

#include "RunResult.h"
#include "../network/ClusterMap.h"
#include "../search/ColumnarInput.h"
#include "../search/ColumnarSearch.h"

#include <functional>
#include <limits>
#include <memory>

namespace infomap {

class Network;
class PartitionSearch;
class TimingRegistry;

/**
 * What a columnar run does beyond its trials.
 *
 * The trials search with all leaf nodes on the same level, and without the expensive steps. When
 * they are done, improveBest() takes those steps once, on the best tree. A tree that is not the
 * best one can become it then, so two more trees are remembered while the trials run:
 *
 *  - the best one of more than two levels. When the best tree is flat, there is more to repair in
 *    this one on some networks.
 *  - the runner-up, which is the one that dissolving modules would bring lowest.
 *
 * Which trees are remembered does not depend on the order in which the trials are done.
 */
class ColumnarRun {
public:
  // Reads the leaf level from the network, which the run can release after this
  ColumnarRun(PartitionSearch& search, const Network& network, bool haveInitialPartition, TimingRegistry& timing);

  // The one for the main search of the run. Each worker of parallel trials makes its own.
  ColumnarSearch& mainSearch() noexcept { return m_mainSearch; }
  std::unique_ptr<ColumnarSearch> makeSearch(PartitionSearch& search) const { return std::make_unique<ColumnarSearch>(search, m_input); }

  // Every other trial of the global index, so that it is the same trials when a run is split up
  bool isFlatFirst(unsigned int trialIndex) const;

  // ===================================================
  // The trials
  // ===================================================

  struct Trial {
    unsigned int index = 0;
    double codelength = 0.0;
    double codelengthIfDissolved = 0.0;
    double oneLevelCodelength = -1.0;
    bool isDeep = false;
  };
  Trial describe(unsigned int trialIndex, double codelength, unsigned int numLevels, const ColumnarSearch& search) const;

  // Whether the tree of a trial can be needed when it is not the best one
  bool mayKeepTree(const Trial& trial) const { return m_tracksRunnerUp || trial.isDeep; }

  // Tell about each trial that is done. `result` is that of the trials before it. Not from several
  // threads at a time.
  void addTrial(const Trial& trial, bool isBest, RunResult& result, const std::function<NodePaths()>& tree);

  // ===================================================
  // After the trials
  // ===================================================

  /**
   * Improve the best tree.
   * @return whether it is another tree than before. If so the search has it, and the result is
   * that of the new tree.
   */
  bool improveBest(RunResult& result, unsigned long firstTrialSeed);

private:
  struct Candidate {
    NodePaths tree;
    double codelength = std::numeric_limits<double>::max();
    unsigned int trialIndex = std::numeric_limits<unsigned int>::max();

    // The first trial wins a tie
    bool isWorseThan(double otherCodelength, unsigned int otherTrialIndex) const;
  };

  bool claimRunnerUp(unsigned int trialIndex, double codelengthIfDissolved, double bestCodelength);

  bool rescueFlat(RunResult& result, unsigned long firstTrialSeed);
  bool repairBest(RunResult& result);
  bool dissolveRunnerUp(RunResult& result);

  PartitionSearch& m_search;
  const Config& m_config;
  TimingRegistry& m_timing;
  ColumnarInput m_input;
  ColumnarSearch m_mainSearch;

  const bool m_keepsGivenTree;
  const bool m_tracksDeepTree;
  const bool m_tracksRunnerUp;
  Candidate m_bestDeep;
  Candidate m_runnerUp; // With the codelength it would get if dissolved
  double m_bestIfDissolved = std::numeric_limits<double>::max(); // The same for the best tree
  double m_oneLevelCodelength = -1.0; // -1 if no trial compared with it
};

} // namespace infomap

#endif // COLUMNAR_RUN_H_
