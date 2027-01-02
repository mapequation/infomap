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
#include "SearchEngine.h"
#include "../network/InitialPartition.h"
#include "../search/columnar/ColumnarInput.h"
#include "../search/columnar/ColumnarSearch.h"

#include <functional>
#include <memory>

namespace infomap {

struct Config;
struct RunResult;
class Network;
struct NetworkFlow;
class PartitionSearch;
class TimingRegistry;

/**
 * What a run has for the columnar engine: the input that its trials share, the trees that it remembers
 * from them, and what it does with those when the trials are done.
 */
class ColumnarRun final : public SearchEngine {
public:
  ColumnarRun(PartitionSearch& search, const Network& network, const NetworkFlow& flow, bool haveInitialPartition, TimingRegistry& timing);

  std::shared_ptr<const ColumnarLevel> leafLevel() const override { return m_input.leaves; }

  std::unique_ptr<TrialSearch> makeTrialSearch(PartitionSearch& search) override { return std::make_unique<ColumnarTrialSearch>(*this, search); }
  TrialSearch& mainSearch() override { return m_mainSearch; }

  bool innerParallelizationChangesSearch() const override { return true; }

  // See ColumnarPostProcessing::run()
  bool improveBest(RunResult& result, unsigned long firstTrialSeed) override;

private:
  class ColumnarTrialSearch final : public TrialSearch {
  public:
    ColumnarTrialSearch(ColumnarRun& run, PartitionSearch& search);

    void run(unsigned int trialIndex) override;
    void scoreTree() override { m_columnar.scoreTree(); }
    void scoreRestoredTree(double codelength) override;

    void describeTrial(const FinishedTrial& trial) override;
    bool mayRememberTree() const override { return m_run.m_trees.mayKeep(m_trial); }
    void rememberTrial(bool isBest, RunResult& result, const std::function<NodePaths()>& tree) override;

    ColumnarSearch& columnar() noexcept { return m_columnar; }

  private:
    ColumnarRun& m_run;
    PartitionSearch& m_search;
    ColumnarSearch m_columnar;
    ColumnarTrial m_trial; // The last one that is done
  };

  PartitionSearch& m_search;
  const Config& m_config;
  TimingRegistry& m_timing;
  ColumnarInput m_input;
  ColumnarTrialSearch m_mainSearch;

  bool m_keepsGivenTree;
  RunnerUpTrees m_trees;
  double m_oneLevelCodelength = -1.0; // Negative if no trial compared with one module
};

} // namespace infomap

#endif // COLUMNAR_RUN_H_
