/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunSession.h"
#include "../core/InfoNode.h"
#include "../network/Network.h"
#include "../utils/FaultInjection.h"
#include "../utils/Log.h"
#include "../utils/OpenMpScopes.h"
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

// The error of the first trial that failed. No exception may leave a parallel region, so it is
// kept here and thrown when the workers are done.
class InfomapBase::RunSession::FirstError {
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
    std::string message;
    try {
      std::rethrow_exception(m_error);
    } catch (const std::exception& e) {
      message = e.what();
    } catch (...) {
      message = "unknown error";
    }
    throw std::runtime_error(fmt::format(FMT_STRING("Parallel trial {}/{} failed: {}"), m_trialIndex + 1, numTrials, message));
  }

private:
  std::mutex m_mutex;
  std::exception_ptr m_error;
  unsigned int m_trialIndex = 0;
};

// The results of the trials as the workers add them, and the best one. The first of the trials
// with the same codelength wins, so it does not depend on which one is done first.
class InfomapBase::RunSession::BestOfParallelTrials {
public:
  explicit BestOfParallelTrials(unsigned int numTrials) : m_codelengths(numTrials, std::numeric_limits<double>::max())
  {
    m_result.numTrials = numTrials;
    m_result.numTopModules.assign(numTrials, 0);
    m_result.bestTreeNeedsRestore = true;
  }

  // Whether a trial can be the best. Without the lock, so that one that cannot need not list its
  // tree. The best codelength only moves down, but for ties, so an old one gives no wrong no.
  bool canWin(double codelength) const noexcept
  {
    return codelength < m_bestCodelength.load(std::memory_order_relaxed) + tolerance;
  }

  // Each trial writes only its own place
  void setTrial(unsigned int trialIndex, double codelength, unsigned int numTopModules)
  {
    m_codelengths[trialIndex] = codelength;
    m_result.numTopModules[trialIndex] = numTopModules;
  }

  // Keep the trial if it is the best so far. The tree is empty if the trial could not win when
  // it was listed. A chain of ties can have raised the best codelength since, and then it is
  // listed here.
  void offer(unsigned int trialIndex, double codelength, unsigned int numLevels, std::string statistics, NodePaths tree, PartitionSearch& search)
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const bool isBetter = codelength < m_result.bestCodelength - tolerance;
    const bool isEarlierTie = std::abs(codelength - m_result.bestCodelength) < tolerance && trialIndex < m_result.bestTrialIndex;
    if (!isBetter && !isEarlierTie)
      return;
    m_result.bestStatistics = std::move(statistics);
    m_result.bestNumLevels = numLevels;
    m_result.bestCodelength = codelength;
    m_result.bestTrialIndex = trialIndex;
    m_result.bestTree = tree.empty() ? leafPaths(search) : std::move(tree);
    m_bestCodelength.store(codelength, std::memory_order_relaxed);
  }

  // When the workers are done
  std::vector<double> takeCodelengths() { return std::move(m_codelengths); }
  RunResult takeResult() { return std::move(m_result); }

private:
  static constexpr double tolerance = 1e-10;

  std::mutex m_mutex;
  RunResult m_result;
  std::vector<double> m_codelengths;
  // The codelength of the best trial, to read without the lock
  std::atomic<double> m_bestCodelength { std::numeric_limits<double>::infinity() };
};

RunResult InfomapBase::RunSession::runParallelTrials()
{
  const unsigned int numTrials = m_config.numTrials;
  const unsigned int numWorkers = numParallelTrialWorkers();
  BestOfParallelTrials best(numTrials);
  FirstError firstError;
  m_infomap.m_codelengths.clear();
  m_timing.resetTrials(numTrials);

#ifdef _OPENMP
  ScopedOpenMpMaxActiveLevels scopedMaxActiveLevels(1);
#pragma omp parallel for schedule(dynamic) num_threads(numWorkers)
#endif
  for (int workerIndex = 0; workerIndex < static_cast<int>(numWorkers); ++workerIndex) {
#ifdef _OPENMP
    m_control.recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
    const auto firstTrial = static_cast<unsigned int>(workerIndex);
    std::unique_ptr<InfomapBase> worker;
    try {
      worker = makeTrialWorker();
    } catch (...) {
      firstError.record(firstTrial);
      continue;
    }

    bool haveLeafNetwork = false;
    for (unsigned int trialIndex = firstTrial; trialIndex < numTrials; trialIndex += numWorkers) {
      try {
        runParallelTrial(*worker, haveLeafNetwork, trialIndex, best);
        haveLeafNetwork = true;
      } catch (...) {
        // The trial may have left the tree half made, so the next one makes the network again
        haveLeafNetwork = false;
        firstError.record(trialIndex);
      }
    }
  }

  // A cancelled trial has recorded an error of its own, but the run was interrupted
  if (m_control.isInterruptRequested())
    throw InterruptionError();
  firstError.throwIfAny(numTrials);

  m_infomap.m_codelengths = best.takeCodelengths();
  return best.takeResult();
}

std::unique_ptr<InfomapBase> InfomapBase::RunSession::makeTrialWorker() const
{
  faultinjection::inject(faultinjection::Site::ParallelTrialWorkerSetup);

  // It keeps the number of trials, which is in the names of the files it writes
  auto config = m_config;
  config.parallelTrials = false;
  config.innerParallelization = false;

  std::unique_ptr<InfomapBase> worker(new InfomapBase(config, m_control));
  // For the headers of the files it writes
  worker->m_inputIdentity = m_infomap.m_inputIdentity;
  worker->m_clusterDataIdentity = m_infomap.m_clusterDataIdentity;
  worker->m_metaDataIdentity = m_infomap.m_metaDataIdentity;
  worker->m_configFingerprint = m_infomap.m_configFingerprint;
  worker->m_baseSeed = m_baseSeed;
  worker->m_haveBaseSeed = true;
  worker->m_search.setFlowSumsToOne(m_flowSumsToOne);
  return worker;
}

void InfomapBase::RunSession::runParallelTrial(InfomapBase& worker, bool haveLeafNetwork, unsigned int trialIndex, BestOfParallelTrials& best)
{
  Log::ScopedMute muteWorkerLogs;
  PartitionSearch& search = worker.m_search;
  seedTrial(search, trialIndex);
  int threadNumber = 0;
#ifdef _OPENMP
  threadNumber = omp_get_thread_num();
#endif
  Stopwatch timer(true);

  if (haveLeafNetwork) {
    search.reset();
  } else {
    search.initNetwork(m_network);
  }
  initTrialPartition(search);
  searchPartition(search);
  search.root().sortChildrenOnFlow();

  std::ostringstream statistics;
  const auto numLevels = printPerLevelCodelength(search.root(), statistics);
  const auto codelength = search.getHierarchicalCodelength();
  const auto numTopModules = search.numTopModules();
  auto tree = best.canWin(codelength) ? leafPaths(search) : NodePaths();
  best.setTrial(trialIndex, codelength, numTopModules);
  m_timing.recordTrial(trialIndex, threadNumber, trialSeed(trialIndex), timer.getElapsedTimeInSec(), codelength, numTopModules, numLevels);

  if (m_config.printAllTrials)
    writeParallelTrial(worker, trialIndex);

  best.offer(trialIndex, codelength, numLevels, statistics.str(), std::move(tree), search);
}

void InfomapBase::RunSession::writeParallelTrial(InfomapBase& worker, unsigned int trialIndex)
{
  std::lock_guard<std::mutex> lock(m_outputMutex);
  auto outputTimer = m_timing.scope("output_s");
  // The header tells how many trials have run, which is one for each file of a worker
  if (worker.m_codelengths.empty())
    worker.m_codelengths.push_back(worker.codelength());
  // The worker has no network of its own to take the names and the metadata of the nodes from
  writeOutputArtifacts(worker, m_network, OutputPhase::AfterPartition, static_cast<int>(m_config.trialOffset + trialIndex + 1));
}

} // namespace infomap
