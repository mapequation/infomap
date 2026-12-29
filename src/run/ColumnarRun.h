/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNAR_RUN_H_
#define COLUMNAR_RUN_H_

#include "RunnerUpTrees.h"
#include "../search/columnar/ColumnarInput.h"
#include "../search/columnar/ColumnarSearch.h"

#include <functional>
#include <memory>

namespace infomap {

struct Config;
struct RunResult;
class Network;
class PartitionSearch;
class TimingRegistry;

/**
 * What a run has for the columnar engine: the input that its trials share, the trees that it remembers
 * from them, and what it does with those when the trials are done.
 */
class ColumnarRun {
public:
  // The leaf level is that of the network, which the run can release after this
  ColumnarRun(PartitionSearch& search, std::shared_ptr<const ColumnarLevel> leafLevel, const Network& network, bool haveInitialPartition, TimingRegistry& timing);

  // The one for the main search of the run. Each worker of parallel trials makes its own.
  ColumnarSearch& mainSearch() noexcept { return m_mainSearch; }
  std::unique_ptr<ColumnarSearch> makeSearch(PartitionSearch& search) const { return std::make_unique<ColumnarSearch>(search, m_input); }

  const std::shared_ptr<const ColumnarLevel>& leafLevel() const noexcept { return m_input.leaves; }

  // Every other trial, by the index in the whole run, so that it is the same ones when a run is split up
  bool isFlatFirst(unsigned int trialIndex) const;

  ColumnarTrial describe(unsigned int trialIndex, double codelength, unsigned int numLevels, const ColumnarSearch& search) const;
  bool mayKeepTree(const ColumnarTrial& trial) const { return m_trees.mayKeep(trial); }

  // Tell about each trial that is done, as RunnerUpTrees::add(). Not from several threads at a time.
  void addTrial(const ColumnarTrial& trial, bool isBest, RunResult& result, const std::function<NodePaths()>& tree);

  // Improve the best tree when the trials are done, see ColumnarPostProcessing::run()
  bool improveBest(RunResult& result, unsigned long firstTrialSeed);

private:
  PartitionSearch& m_search;
  const Config& m_config;
  TimingRegistry& m_timing;
  ColumnarInput m_input;
  ColumnarSearch m_mainSearch;

  bool m_keepsGivenTree;
  RunnerUpTrees m_trees;
  double m_oneLevelCodelength = -1.0; // Negative if no trial compared with one module
};

} // namespace infomap

#endif // COLUMNAR_RUN_H_
