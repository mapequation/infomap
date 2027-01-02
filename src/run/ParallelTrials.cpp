/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunSession.h"
#include "BestOfTrials.h"
#include "../config/Config.h"
#include "../network/InitialPartition.h"
#include "../output/OutputArtifacts.h"
#include "../output/RunRecord.h"
#include "../search/PartitionSearch.h"
#include "../search/RunControl.h"
#include "../utils/FaultInjection.h"
#include "../utils/InfomapError.h"
#include "../utils/Log.h"
#include "../utils/Stopwatch.h"
#include "../utils/format.h"

#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

// It is made when the thread gets its first trial, and has the leaf nodes from then on
struct RunSession::TrialWorker {
  TrialWorker(const Config& config, RunControl& control) : search(config, control) {}

  PartitionSearch search;
  std::unique_ptr<TrialSearch> trialSearch;
  bool haveLeafNetwork = false;
};

// The error of the first trial that failed. No exception may leave a parallel region, so it is
// kept here and thrown when the workers are done.
class RunSession::FirstError {
public:
  // Call it where the exception is caught
  void record(unsigned int trialIndex)
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_error || trialIndex < m_trialIndex) {
      m_error = std::current_exception();
      m_trialIndex = trialIndex;
    }
  }

  void throwIfAny(unsigned int numTrials) const
  {
    if (!m_error)
      return;
    const auto messageOf = [&](const char* error) { return fmt::format(FMT_STRING("Parallel trial {}/{} failed: {}"), m_trialIndex + 1, numTrials, error); };
    try {
      std::rethrow_exception(m_error);
    } catch (const InfomapError& e) {
      throw InfomapError(e.code(), messageOf(e.what()));
    } catch (const std::exception& e) {
      throw std::runtime_error(messageOf(e.what()));
    } catch (...) {
      throw std::runtime_error(messageOf("unknown error"));
    }
  }

private:
  std::mutex m_mutex;
  std::exception_ptr m_error;
  unsigned int m_trialIndex = 0;
};

RunResult RunSession::runParallelTrials()
{
  const unsigned int numTrials = m_config.numTrials;
  RunResult result;
  result.trials.resize(numTrials);
  BestOfTrials best(result, true);
  FirstError firstError;
  m_record.codelengths.clear();

  // Every thread takes a trial at a time. One that finds none left stays in the team, and takes
  // tasks from the searches of the trials that still run.
#ifdef _OPENMP
#pragma omp parallel
#endif
  {
    // The whole team, as a thread without a trial of its own can take a part of a search
    const Log::ScopedMute muteWorkerLogs;
#ifdef _OPENMP
    m_control.recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
    std::unique_ptr<TrialWorker> worker;
#ifdef _OPENMP
#pragma omp for schedule(dynamic, 1)
#endif
    for (int i = 0; i < static_cast<int>(numTrials); ++i) {
      const auto trialIndex = static_cast<unsigned int>(i);
      try {
        if (worker == nullptr)
          worker = makeTrialWorker();
        runParallelTrial(*worker, trialIndex, result, best);
      } catch (...) {
        // The trial may have left the tree half made, so the next one makes the network again
        if (worker != nullptr)
          worker->haveLeafNetwork = false;
        firstError.record(trialIndex);
      }
    }
  }

  // A cancelled trial has recorded an error of its own, but the run was interrupted
  if (m_control.isInterruptRequested())
    throw InterruptionError();
  firstError.throwIfAny(numTrials);

  for (const auto& trial : result.trials)
    m_record.codelengths.push_back(trial.codelength);
  return result;
}

std::unique_ptr<RunSession::TrialWorker> RunSession::makeTrialWorker() const
{
  faultinjection::inject(faultinjection::Site::ParallelTrialWorkerSetup);

  // It keeps the number of trials, which is in the names of the files it writes
  auto config = m_config;
  config.parallelTrials = false;
  // There is one thread for the search here
  config.innerParallelization = m_config.innerParallelization && m_engine->innerParallelizationChangesSearch();

  auto worker = std::make_unique<TrialWorker>(config, m_control);
  worker->search.tree().setFlowSumsToOne(m_flowSumsToOne);
  worker->trialSearch = m_engine->makeTrialSearch(worker->search);
  return worker;
}

void RunSession::runParallelTrial(TrialWorker& worker, unsigned int trialIndex, RunResult& result, BestOfTrials& best)
{
  PartitionSearch& search = worker.search;
  TrialSearch& trialSearch = *worker.trialSearch;
  seedTrial(search, trialIndex);
  int threadNumber = 0;
#ifdef _OPENMP
  threadNumber = omp_get_thread_num();
#endif
  auto timer = Stopwatch::started();

  if (worker.haveLeafNetwork) {
    search.reset();
  } else {
    search.initNetwork(m_network, m_flow, m_search.tree(), m_engine->leafLevel());
    worker.haveLeafNetwork = true;
  }
  initTrialPartition(search);
  searchPartition(search, trialSearch, trialIndex);
  const auto trial = finishTrial(search, trialSearch, trialIndex);
  auto tree = best.mayNeedTree(trial, trialSearch) ? leafPaths(search.tree()) : NodePaths();
  // Each trial writes only its own place
  result.trials[trialIndex] = { trialSeed(trialIndex), trial.codelength, search.tree().numTopModules(), static_cast<unsigned int>(trial.levels.size()), threadNumber, timer.getElapsedTimeInSec() };

  if (m_config.printAllTrials)
    writeParallelTrial(search.tree(), trialIndex);

  best.add(trial, trialSearch, search.tree(), std::move(tree));
}

void RunSession::writeParallelTrial(PartitionTree& partition, unsigned int trialIndex)
{
  std::lock_guard<std::mutex> lock(m_outputMutex);
  auto outputTimer = m_timing.scope("output_s");
  // The header tells how many trials have run, which is one for each file of a worker
  RunRecord record = m_record;
  record.codelengths = { partition.getHierarchicalCodelength() };
  writeResultArtifacts({ partition, m_network, record }, m_config.trialOffset + trialIndex + 1);
}

} // namespace infomap
