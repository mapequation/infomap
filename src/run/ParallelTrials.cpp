/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunSession.h"
#include "../core/InfoNode.h"
#include "../output/PerLevelCodelength.h"
#include "../network/Network.h"
#include "../utils/FaultInjection.h"
#include "../utils/InfomapError.h"
#include "../utils/Log.h"
#include "../utils/Stopwatch.h"
#include "../utils/format.h"

#include <atomic>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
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
  std::unique_ptr<ColumnarSearch> columnar;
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

// The results of the trials as the workers add them, and the best one. The first of the trials
// with the same codelength wins, so it does not depend on which one is done first.
class RunSession::BestOfParallelTrials {
public:
  BestOfParallelTrials(unsigned int numTrials, ColumnarRun* columnar) : m_columnar(columnar)
  {
    m_result.trials.resize(numTrials);
    m_result.bestTreeNeedsRestore = true;
  }

  // Whether a trial can be the best. Without the lock, so that one that cannot need not list its
  // tree. The best codelength only moves down, but for ties, so an old one gives no wrong no.
  bool canWin(double codelength) const noexcept
  {
    return codelength < m_bestCodelength.load(std::memory_order_relaxed) + tolerance;
  }

  // Each trial writes only its own place
  void setTrial(unsigned int trialIndex, const TrialResult& trial) { m_result.trials[trialIndex] = trial; }

  // Keep the trial if it is the best so far. The tree is empty if the trial could not win when
  // it was listed. A chain of ties can have raised the best codelength since, and then it is
  // listed here.
  void offer(unsigned int trialIndex, std::string statistics, NodePaths tree, PartitionSearch& search, const ColumnarTrial& columnarTrial)
  {
    const auto codelength = m_result.trials[trialIndex].codelength;
    std::lock_guard<std::mutex> lock(m_mutex);
    const bool isBetter = codelength < m_result.bestCodelength - tolerance;
    const bool isEarlierTie = std::abs(codelength - m_result.bestCodelength) < tolerance && trialIndex < m_result.bestTrialIndex;
    if (m_columnar != nullptr)
      m_columnar->addTrial(columnarTrial, isBetter || isEarlierTie, m_result, [&] { return tree.empty() ? leafPaths(search) : tree; });
    if (!isBetter && !isEarlierTie)
      return;
    m_result.bestStatistics = std::move(statistics);
    m_result.bestNumLevels = m_result.trials[trialIndex].numLevels;
    m_result.bestCodelength = codelength;
    m_result.bestTrialIndex = trialIndex;
    m_result.bestTree = tree.empty() ? leafPaths(search) : std::move(tree);
    m_bestCodelength.store(codelength, std::memory_order_relaxed);
  }

  // When the workers are done
  RunResult takeResult() { return std::move(m_result); }

private:
  static constexpr double tolerance = 1e-10;

  std::mutex m_mutex;
  ColumnarRun* m_columnar; // Remembers trees besides the best one
  RunResult m_result;
  // The codelength of the best trial, to read without the lock
  std::atomic<double> m_bestCodelength { std::numeric_limits<double>::infinity() };
};

RunResult RunSession::runParallelTrials()
{
  const unsigned int numTrials = m_config.numTrials;
  BestOfParallelTrials best(numTrials, m_columnar.get());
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
        runParallelTrial(*worker, trialIndex, best);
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

  auto result = best.takeResult();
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
  // Of the columnar search it changes the result, and not only the number of threads. There is one
  // thread for it here.
  config.innerParallelization = m_config.innerParallelization && m_columnar;

  auto worker = std::make_unique<TrialWorker>(config, m_control);
  worker->search.setFlowSumsToOne(m_flowSumsToOne);
  if (m_columnar)
    worker->columnar = m_columnar->makeSearch(worker->search);
  return worker;
}

void RunSession::runParallelTrial(TrialWorker& worker, unsigned int trialIndex, BestOfParallelTrials& best)
{
  PartitionSearch& search = worker.search;
  seedTrial(search, trialIndex);
  int threadNumber = 0;
#ifdef _OPENMP
  threadNumber = omp_get_thread_num();
#endif
  Stopwatch timer(true);

  if (worker.haveLeafNetwork) {
    search.reset();
  } else {
    search.initNetwork(m_network, m_columnar ? m_columnar->leafLevel() : nullptr);
    worker.haveLeafNetwork = true;
  }
  initTrialPartition(search);
  searchPartition(search, worker.columnar.get(), trialIndex);
  search.root().sortChildrenOnFlow();

  std::ostringstream statistics;
  const auto levels = perLevelCodelength(search.root());
  printPerLevelCodelength(levels, statistics);
  const auto numLevels = static_cast<unsigned int>(levels.size());
  const auto codelength = search.getHierarchicalCodelength();
  const auto columnarTrial = m_columnar ? m_columnar->describe(trialIndex, codelength, numLevels, *worker.columnar) : ColumnarTrial();
  const bool mayNeedTree = best.canWin(codelength) || (m_columnar && m_columnar->mayKeepTree(columnarTrial));
  auto tree = mayNeedTree ? leafPaths(search) : NodePaths();
  best.setTrial(trialIndex, { trialSeed(trialIndex), codelength, search.numTopModules(), numLevels, threadNumber, timer.getElapsedTimeInSec() });

  if (m_config.printAllTrials)
    writeParallelTrial(search, trialIndex);

  best.offer(trialIndex, statistics.str(), std::move(tree), search, columnarTrial);
}

void RunSession::writeParallelTrial(PartitionSearch& search, unsigned int trialIndex)
{
  std::lock_guard<std::mutex> lock(m_outputMutex);
  auto outputTimer = m_timing.scope("output_s");
  // The header tells how many trials have run, which is one for each file of a worker
  RunRecord record = m_record;
  record.codelengths = { search.getHierarchicalCodelength() };
  writeResultArtifacts({ search, m_network, record }, m_config.trialOffset + trialIndex + 1);
}

} // namespace infomap
