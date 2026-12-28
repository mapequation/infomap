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
#include "../utils/Date.h"
#include "../utils/Stopwatch.h"

#include <vector>

namespace infomap {

// What a run was, for the headers of the files it writes and for its reports
struct RunRecord {
  Date startDate;
  Date endDate;
  Stopwatch elapsedTime = Stopwatch(false);

  // The seed that the run was asked for. The settings hold the seed of a trial while it runs.
  unsigned long baseSeed = 0;
  bool haveBaseSeed = false;

  // Taken once when the run starts, so that everything it writes has the same ones
  RunIdentities identities;

  // The flow model that the run was asked for, if it ran with the directed one instead
  FlowModel replacedFlowModel = FlowModel::undirected;
  bool isFlowModelReplaced = false;

  // The settings for the kind of input as they were before the run set them after the network. The
  // next run can have another kind of network.
  struct InputSettings {
    bool stateInput = false;
    bool stateOutput = false;
    bool multilayerInput = false;
  };
  InputSettings givenInputSettings;
  bool areInputSettingsReplaced = false;

  // Of each trial that has run
  std::vector<double> codelengths;

  void restoreFlowModel(Config& config) noexcept
  {
    if (isFlowModelReplaced)
      config.flowModel = replacedFlowModel;
    isFlowModelReplaced = false;
  }

  // Undo what the run changed in its settings to fit the network
  void restoreSettings(Config& config) noexcept
  {
    restoreFlowModel(config);
    if (areInputSettingsReplaced) {
      config.stateInput = givenInputSettings.stateInput;
      config.stateOutput = givenInputSettings.stateOutput;
      config.multilayerInput = givenInputSettings.multilayerInput;
    }
    areInputSettingsReplaced = false;
  }

  // The seed that `config` asks for if nothing has run
  unsigned long seed(const Config& config) const noexcept { return haveBaseSeed ? baseSeed : config.seedToRandomNumberGenerator; }
};

} // namespace infomap

#endif // RUN_RECORD_H_
