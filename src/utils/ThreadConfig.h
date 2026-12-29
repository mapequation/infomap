/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef THREAD_CONFIG_H_
#define THREAD_CONFIG_H_

#include <cstdint>

namespace infomap {

// A thread count of 0 means "absent / not specified" (C++14 — no std::optional).
struct ThreadSources {
  unsigned int explicitThreads = 0; // --num-threads N (0 = auto)
  unsigned int infomapEnv = 0; // INFOMAP_NUM_THREADS
  unsigned int slurmCpusPerTask = 0; // SLURM_CPUS_PER_TASK
  unsigned int ompEnv = 0; // OMP_NUM_THREADS
  unsigned int cpusetCount = 0; // sched_getaffinity
  unsigned int hardwareConcurrency = 1; // always >= 1, final fallback
  bool poolLostInFork = false; // see threadPoolLostInFork()
};

enum class ThreadSource : std::uint8_t { Explicit,
                                         InfomapEnv,
                                         Slurm,
                                         Omp,
                                         Cpuset,
                                         Hardware,
                                         ForkedProcess };

struct ThreadBudget {
  unsigned int threads = 1;
  ThreadSource source = ThreadSource::Hardware;
};

// Pure: first non-zero source in precedence order wins, clamped to >= 1. A
// process that lost its thread pool gets one thread, whatever it asked for.
ThreadBudget resolveThreadBudget(const ThreadSources& sources);

// Human-readable source label for logs / JSON (e.g. "SLURM_CPUS_PER_TASK").
const char* threadSourceName(ThreadSource source);

// Production wiring: reads env vars + sched_getaffinity + hardware_concurrency.
ThreadSources readThreadSourcesFromEnv();

// Call before a run on more than one thread, which starts the OpenMP pool.
void noteThreadPoolStarted();

// Whether this process was forked from one that had started the pool. A fork
// copies the pool's bookkeeping but not its threads, and GNU's OpenMP then waits
// for them forever: Python's multiprocessing and R's mclapply() both fork.
bool threadPoolLostInFork();

// Whether the calling thread may make OpenMP tasks. With LLVM's OpenMP, once a thread that made
// tasks has exited, the next tasks of the process crash or never end. The main thread and the
// pool's own threads stay. A thread that a program starts for a run, as a web server does, may
// not, so it leaves that to the pool and does its own part without tasks.
bool mayMakeTasks();

} // namespace infomap

#endif // THREAD_CONFIG_H_
