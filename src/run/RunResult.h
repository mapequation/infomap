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

#include <limits>
#include <string>
#include <vector>

namespace infomap {

// What the trials of a run ended with. The codelength of each trial is kept by the Infomap
// instance, as the output files list them.
struct RunResult {
  unsigned int numTrials = 0; // The trials that ran: fewer than asked for if stoppedEarly
  bool stoppedEarly = false; // --converge found that the codelength no longer improves
  std::vector<unsigned int> numTopModules; // Of each trial
  unsigned int threadsUsed = 1;

  // The best trial
  unsigned int bestTrialIndex = 0;
  double bestCodelength = std::numeric_limits<double>::max();
  unsigned int bestNumLevels = 0;
  std::string bestStatistics; // The codelength and the modules of each level, as text
  NodePaths bestTree;
  bool bestTreeNeedsRestore = false; // No trial ran on the main instance
};

} // namespace infomap

#endif // RUN_RESULT_H_
