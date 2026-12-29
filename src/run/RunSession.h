/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_SESSION_H_
#define RUN_SESSION_H_

#include "ColumnarRun.h"
#include "RunResult.h"
#include "RunThreads.h"
#include "../output/OutputArtifacts.h"
#include "../output/OutputPreflight.h"
#include "../output/PartitionResult.h"
#include "../network/ClusterMap.h"
#include "../network/Network.h"
#include "../search/PartitionSearch.h"
#include "../search/RunControl.h"
#include "../utils/TimingRegistry.h"

#include <memory>
#include <mutex>
#include <vector>

namespace infomap {

class BestOfTrials;
struct FinishedTrial;

// One run: it prepares the network and its flow, runs the trials, leaves the search with the best
// solution and tells about it.
class RunSession {
public:
  RunSession(PartitionSearch& search, RunControl& control, Network& network, const PartitionRows& initialPartition, RunRecord& record)
      : m_search(search), m_control(control), m_config(search.getConfig()), m_network(network), m_initialPartition(initialPartition), m_record(record), m_threads(m_config) {}

  void run();

private:
  class FirstError;

  // ===================================================
  // The steps of a run
  // ===================================================

  RunResult findBestPartition();
  void prepareNetwork();
  void checkNetworkNotEmpty();
  void recordIdentities();

  // Whether classifyNetwork() will turn on state output. Known as soon as the network is read,
  // which is when the output files are planned.
  HigherOrderInput higherOrderInput() const;

  // Settle the settings that depend on the kind of network
  void classifyNetwork();
  void useDirectedFlow();
  void calculateFlow();
#if INFOMAP_FEATURE_METADATA_ENCODING
  // With --meta-data-encoding: the flow of the steps that are coded, for the search to read in
  // the place of the flow of the walk
  void calculateMetaDataEncodingFlow();
#endif
  void initLeafNetwork(std::shared_ptr<const ColumnarLevel> leafLevel);
  void writeNetwork(OutputPhase phase, const char* timerName);

  // The trials read the nodes and links from the instance, and the output reads the names only
  void releaseNetwork();

  // Parse --cluster-data once for all trials
  void readClusterData();

  // Resolve a flat initial partition, from --cluster-data or set on the instance, against the
  // leaf nodes once for all trials
  void resolveInitialPartition();
  bool haveInitialPartition() const;

  // How many trials to run at the same time, or 0 to run them one by one
  unsigned int planTrialWorkers() const;

  // Give the search the tree of the best trial, if it holds the tree of another one
  void restoreBestTrial(const RunResult& result);

  // To the files without a trial number, which every trial that is better than those before it takes over
  void writeBestTrial();

  PartitionResult partitionResult() noexcept { return { m_search.tree(), m_network, m_record }; }

  // ===================================================
  // The trials
  // ===================================================

  RunResult runTrials();
  void runTrial(RunResult& result, BestOfTrials& best);

  // --converge stops when this many trials in a row have not improved the best codelength. It
  // depends on the codelengths only, so the same input and seed give the same number of trials.
  bool haveTrialsConverged(unsigned int numTrials, unsigned int numTrialsSinceImprovement) const;

  // The seed of a trial, the same however the trial is run: on its own, in parallel, or in
  // another run that starts at --trial-offset. The engine takes its low 32 bits.
  unsigned long trialSeed(unsigned int trialIndex) const;

  // Seed the engine, and the settings, which the searches in the modules take their seed from
  void seedTrial(PartitionSearch& search, unsigned int trialIndex) const;

  void initTrialPartition(PartitionSearch& search) const;
  // With the columnar search if there is one
  void searchPartition(PartitionSearch& search, ColumnarSearch* columnar, unsigned int trialIndex) const;
  // Put the tree in flow order and tell what the search has found
  FinishedTrial finishTrial(PartitionSearch& search, const ColumnarSearch* columnar, unsigned int trialIndex) const;
  void logTrialResult(unsigned int trialIndex, double seconds) const;

  // The searches of a thread that runs trials
  struct TrialWorker;

  RunResult runParallelTrials();
  std::unique_ptr<TrialWorker> makeTrialWorker() const;
  void runParallelTrial(TrialWorker& worker, unsigned int trialIndex, RunResult& result, BestOfTrials& best);
  void writeParallelTrial(PartitionTree& partition, unsigned int trialIndex);

  PartitionSearch& m_search;
  RunControl& m_control;
  Config& m_config;
  Network& m_network;
  const PartitionRows& m_initialPartition;
  RunRecord& m_record;
  RunThreads m_threads;
  TimingRegistry m_timing;
  std::unique_ptr<ColumnarRun> m_columnar; // With --columnar

  // The seed that the run was asked for. The settings hold the seed of a trial while it runs.
  const unsigned long m_baseSeed = m_config.seedToRandomNumberGenerator;

  NetworkSize m_networkSize;
  unsigned int m_numTrialWorkers = 0; // See planTrialWorkers()
  bool m_flowSumsToOne = false;
  std::mutex m_outputMutex;

  ClusterMap m_clusterData;
  // The flat initial partition as a module index for each leaf node
  std::vector<unsigned int> m_initialModules;
  bool m_haveInitialModules = false;
  bool m_haveWrittenBestTrial = false;
};

} // namespace infomap

#endif // RUN_SESSION_H_
