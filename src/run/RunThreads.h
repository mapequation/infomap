/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_THREADS_H_
#define RUN_THREADS_H_

#include "../utils/ThreadConfig.h"

namespace infomap {

struct Config;

// The threads that a run may use, from the settings, the environment or the machine
class RunThreads {
public:
  explicit RunThreads(const Config& config);

  const ThreadBudget& budget() const noexcept { return m_budget; }

  // The budget as OpenMP takes it
  int openMpThreads() const noexcept;

  /**
   * Tell how the threads are used, and warn if they are more than the CPUs.
   *
   * @param numTrialWorkers the trials that run at the same time, or 0 if they run one by one
   */
  void print(const Config& config, unsigned int numTrialWorkers) const;

private:
  void warnAboutTooManyThreads(const Config& config, unsigned int numTrialWorkers) const;

  ThreadBudget m_budget;
  unsigned int m_numCpusInSet = 0; // 0 if not known
};

} // namespace infomap

#endif // RUN_THREADS_H_
