/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_RECORD_H_
#define RUN_RECORD_H_

#include "../config/Config.h"
#include "RunMetadata.h"
#include "../flow/NetworkFlow.h"
#include "../utils/Date.h"
#include "../utils/Stopwatch.h"

#include <map>
#include <vector>

namespace infomap {

// What a run was, for the headers of the files it writes and for its reports
struct RunRecord {
  Date startDate;
  Date endDate;
  Stopwatch elapsedTime;

  // The seed that the run was asked for. The settings hold the seed of a trial while it runs.
  unsigned long baseSeed = 0;
  bool haveBaseSeed = false;

  // Taken once when the run starts, so that everything it writes has the same ones
  RunIdentities identities;

  // The meta data that the run used. The network has only its own, not that of the run's file.
  std::map<unsigned int, std::vector<int>> metaData;

  // The flow model that the run was asked for, if it ran with the directed one instead
  FlowModel replacedFlowModel = FlowModel::undirected;
  bool isFlowModelReplaced = false;

  // How the iteration for the flow went. It outlives the flow.
  FlowConvergence flowConvergence;

  // Of each trial that has run
  std::vector<double> codelengths;

  // The seed that `config` asks for if nothing has run
  unsigned long seed(const Config& config) const noexcept { return haveBaseSeed ? baseSeed : config.seedToRandomNumberGenerator; }
};

} // namespace infomap

#endif // RUN_RECORD_H_
