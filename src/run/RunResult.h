/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_RESULT_H_
#define RUN_RESULT_H_

#include "../network/ClusterMap.h"
#include "../utils/ThreadConfig.h"

#include <limits>
#include <string>
#include <vector>

namespace infomap {

// The size of the network as it ran
struct NetworkSize {
  unsigned long long nodes = 0;
  unsigned long long links = 0;
  bool directed = false; // As the search reads the links: undirdir keeps every link directed as given
};

struct TrialResult {
  unsigned long seed = 0;
  double codelength = std::numeric_limits<double>::max();
  unsigned int numTopModules = 0;
  unsigned int numLevels = 0;
  int thread = 0; // That ran the trial
  double seconds = 0.0;
};

// What a run has found, which is what its summary and its reports tell. The best partition itself
// is in the search.
struct RunResult {
  NetworkSize network; // Kept, as a run from the command line releases the network
  ThreadBudget threads;
  unsigned int numThreadsUsed = 1;

  std::vector<TrialResult> trials; // Fewer than asked for if stoppedEarly
  bool stoppedEarly = false; // --converge found that the codelength no longer improves

  // The best trial
  unsigned int bestTrialIndex = 0;
  double bestCodelength = std::numeric_limits<double>::max();
  unsigned int bestNumLevels = 0;
  std::string bestStatistics; // The codelength and the modules of each level, as text
  NodePaths bestTree;
  bool bestTreeNeedsRestore = false; // No trial ran on the main instance
  bool searchHasBestTree = false; // It was improved after the trials, and left in the search

  unsigned int numTrials() const noexcept { return static_cast<unsigned int>(trials.size()); }
};

} // namespace infomap

#endif // RUN_RESULT_H_
