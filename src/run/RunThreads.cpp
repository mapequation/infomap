/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunThreads.h"
#include "../config/Config.h"
#include "../utils/Console.h"
#include "../utils/format.h"

#include <algorithm>
#include <limits>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

RunThreads::RunThreads(const Config& config)
{
  ThreadSources sources = readThreadSourcesFromEnv();
  sources.explicitThreads = config.numThreads; // 0 = auto
  m_budget = resolveThreadBudget(sources);
  m_numCpusInSet = sources.cpusetCount;
  if (m_budget.threads > 1)
    noteThreadPoolStarted();
}

int RunThreads::openMpThreads() const noexcept
{
  // The budget is unsigned, and a value above INT_MAX would be a negative number of threads
  return static_cast<int>(std::min(m_budget.threads, static_cast<unsigned int>(std::numeric_limits<int>::max())));
}

void RunThreads::print(const Config& config, unsigned int numTrialWorkers) const
{
#ifdef _OPENMP
  // Prefer the size of the cpuset, which is what a job on a cluster is given: omp_get_num_procs()
  // does not know of the affinity
  const unsigned int cpus = m_numCpusInSet > 0 ? m_numCpusInSet : static_cast<unsigned int>(std::max(1, omp_get_num_procs()));
  Console console;
  console.section("Threads");
  console.metric("CPUs available", fmt::to_string(cpus));
  console.metric("Thread budget", fmt::format(FMT_STRING("{} ({})"), m_budget.threads, threadSourceName(m_budget.source)));
  console.metric("Inner parallelization", config.innerParallelization ? "enabled" : "disabled");
  warnAboutTooManyThreads(config, numTrialWorkers);
#else
  static_cast<void>(config);
  static_cast<void>(numTrialWorkers);
#endif
}

void RunThreads::warnAboutTooManyThreads(const Config& config, unsigned int numTrialWorkers) const
{
  // Whatever the budget is from: the number can be wrong in the environment too
  if (m_numCpusInSet > 0 && m_budget.threads > m_numCpusInSet)
    Console::warn(0, "Thread budget {} ({}) exceeds the available cpuset of {} CPUs; this may oversubscribe the node.", m_budget.threads, threadSourceName(m_budget.source), m_numCpusInSet);

  if (m_budget.source == ThreadSource::ForkedProcess && config.numThreads > 1)
    Console::warn(0, "--num-threads {} is not used: this process was forked from one that had already run on several threads, and can only run on one.", config.numThreads);

  const bool haveInnerThreads = config.innerParallelization && numTrialWorkers == 0;
  const unsigned int numInnerThreads = haveInnerThreads ? m_budget.threads : 1;
  const unsigned int numWorkers = std::max(1u, numTrialWorkers);
  const unsigned int demand = numWorkers * numInnerThreads;
  if (m_numCpusInSet > 0 && demand > m_numCpusInSet)
    Console::warn(0, "{} trial workers × {} inner threads = {} exceeds the available cpuset of {} CPUs.", numWorkers, numInnerThreads, demand, m_numCpusInSet);
}

} // namespace infomap
