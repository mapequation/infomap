/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_SESSION_H_
#define RUN_SESSION_H_

#include "RunResult.h"
#include "../io/OutputPlan.h"
#include "../io/PartitionResult.h"
#include "../io/RunReport.h"
#include "../network/ClusterMap.h"
#include "../network/Network.h"
#include "../search/PartitionSearch.h"
#include "../search/RunControl.h"
#include "../utils/ThreadConfig.h"
#include "../utils/TimingRegistry.h"

#include <memory>
#include <mutex>
#include <vector>

namespace infomap {

// What the instance gives a run besides its settings
struct RunInput {
  Network& network;
  const PartitionRows& initialPartition;
  // Of the file that the network was read from, if the settings do not name it
  const InputIdentity& networkIdentity;
};

// One run: it prepares the network and its flow, runs the trials and leaves the search with the
// best solution.
class RunSession {
public:
  RunSession(PartitionSearch& search, RunControl& control, const RunInput& input, RunRecord& record, TimingRegistry& timing)
      : m_search(search), m_control(control), m_config(search.getConfig()), m_input(input), m_network(input.network), m_record(record), m_timing(timing) {}

  RunResult run();

  /**
   * Give the search the tree of the best trial, if it holds the tree of another one.
   */
  void restoreBestTrial(const RunResult& result);

  PartitionResult partitionResult() noexcept { return { m_search, m_network, m_record }; }

  // The size of the network that ran, also after a run from the command line has released it
  const RunReportNetwork& networkSize() const noexcept { return m_networkSize; }
  const ThreadBudget& threadBudget() const noexcept { return m_threadBudget; }

private:
  class FirstError;
  class BestOfParallelTrials;

  // ===================================================
  // Before the trials
  // ===================================================

  void resolveThreads();
  void checkNetworkNotEmpty();
  void recordIdentities();

  // Whether classifyNetwork() will turn on state output. Known as soon as the network is read,
  // which is when the output files are planned.
  HigherOrderInput higherOrderInput() const;

  // Settle the settings that depend on the kind of network
  void classifyNetwork();
  void calculateFlow();
  void initLeafNetwork();
  void writeNetwork(OutputPhase phase, const char* timerName);

  // The trials read the nodes and links from the instance, and the output reads the names only
  void releaseNetwork();

  // Parse --cluster-data once for all trials
  void readClusterData();

  // Resolve a flat initial partition, from --cluster-data or set on the instance, against the
  // leaf nodes once for all trials
  void resolveInitialPartition();
  bool haveInitialPartition() const;

  bool canRunParallelTrials() const;
  unsigned int numParallelTrialWorkers() const;
  void logThreads() const;

  // ===================================================
  // The trials
  // ===================================================

  RunResult runTrials();
  void runTrial(unsigned int trialIndex, RunResult& result);

  // --converge stops when this many trials in a row have not improved the best codelength. It
  // depends on the codelengths only, so the same input and seed give the same number of trials.
  bool haveTrialsConverged(unsigned int numTrials, unsigned int numTrialsSinceImprovement) const;

  // The seed of a trial, the same however the trial is run: on its own, in parallel, or in
  // another run that starts at --trial-offset. The engine takes its low 32 bits.
  unsigned long trialSeed(unsigned int trialIndex) const;

  // Seed the engine, and the settings, which the searches in the modules take their seed from
  void seedTrial(PartitionSearch& search, unsigned int trialIndex) const;

  void initTrialPartition(PartitionSearch& search) const;
  void searchPartition(PartitionSearch& search) const;
  void logTrialResult(unsigned int trialIndex, double seconds) const;
  void keepBestTrial(unsigned int trialIndex, RunResult& result);

  RunResult runParallelTrials();
  std::unique_ptr<PartitionSearch> makeTrialWorker() const;
  void runParallelTrial(PartitionSearch& search, bool haveLeafNetwork, unsigned int trialIndex, BestOfParallelTrials& best);
  void writeParallelTrial(PartitionSearch& search, unsigned int trialIndex);

  PartitionSearch& m_search;
  RunControl& m_control;
  Config& m_config;
  const RunInput m_input;
  Network& m_network;
  RunRecord& m_record;
  TimingRegistry& m_timing;
  RunReportNetwork m_networkSize;

  // The seed that the run was asked for. The settings hold the seed of a trial while it runs.
  const unsigned long m_baseSeed = m_config.seedToRandomNumberGenerator;

  ThreadBudget m_threadBudget;
  unsigned int m_numCpusInSet = 0; // 0 if not known
  bool m_runParallelTrials = false;
  bool m_flowSumsToOne = false;
  std::mutex m_outputMutex;

  ClusterMap m_clusterData;
  // The flat initial partition as a module index for each leaf node
  std::vector<unsigned int> m_initialModules;
  bool m_haveInitialModules = false;
};

// The path to each leaf node of the tree, by state id and in the order of the tree
NodePaths leafPaths(PartitionSearch& search);

} // namespace infomap

#endif // RUN_SESSION_H_
