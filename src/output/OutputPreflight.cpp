/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputPreflight.h"
#include "../config/Config.h"
#include "../utils/FileSystem.h"
#include "../utils/InfomapError.h"
#include "OutputPlan.h"
#include "../utils/format.h"

#include <algorithm>
#include <string>
#include <vector>

namespace infomap {

namespace {

  // Every file the run reads. Writing a result over any of them destroys input.
  std::vector<std::string> inputPaths(const Config& config)
  {
    std::vector<std::string> inputs;
    inputs.push_back(config.networkFile);
    inputs.push_back(config.clusterDataFile);
    inputs.push_back(config.metaDataFile);
    inputs.insert(inputs.end(), config.additionalInput.begin(), config.additionalInput.end());
    return inputs;
  }

  struct PlannedFile {
    std::string path;
    std::string option; // That gives the path. Empty if it is named by the output directory and name.
  };

  // Every file that a run from the command line writes, in all phases and for all trials
  std::vector<PlannedFile> plannedFiles(Config config, HigherOrderInput higherOrder)
  {
    // The settings get this from the network before the first file is written. A caller can have
    // set it too, and it is never taken back.
    if (higherOrder == HigherOrderInput::Yes)
      config.setStateOutput();

    std::vector<PlannedFile> files;
    const auto add = [&](OutputPhase phase, unsigned int trial, bool onlyTree = false) {
      for (const auto& artifact : planOutputArtifacts(config, phase, trial)) {
        if (!onlyTree || artifact.kind == OutputKind::Tree)
          files.push_back({ artifact.filename, "" });
      }
    };
    add(OutputPhase::BeforeFlow, 0);
    add(OutputPhase::AfterFlow, 0);
    if (!config.noFinalOutput)
      add(OutputPhase::AfterPartition, 0);
    // The results of the trials come with the tree of the best one, which can be any of them
    const bool onlyTree = !writesAllTrials(config);
    if (!onlyTree || !config.trialResultsPath.empty()) {
      for (unsigned int i = 0; i < config.numTrials; ++i)
        add(OutputPhase::AfterPartition, config.trialOffset + i + 1, onlyTree);
    }
    for (const auto& report : planReportArtifacts(config))
      files.push_back({ report.path, report.option });
    return files;
  }

  // Whatever --no-overwrite says, as the input would be lost. A plain command can do it, when it
  // writes to the directory of the input in the format of the input, as with
  // `Infomap net.json . -o json`.
  void refuseToOverwriteInput(const std::vector<PlannedFile>& files, const Config& config)
  {
    const auto inputs = inputPaths(config);
    for (const auto& file : files) {
      const auto output = normalizePathForComparison(file.path);
      const auto input = std::find_if(inputs.begin(), inputs.end(), [&output](const std::string& path) {
        return !path.empty() && normalizePathForComparison(path) == output;
      });
      if (input == inputs.end())
        continue;
      const auto guidance = file.option.empty()
          ? std::string("Write to a different directory, or pass --out-name to give the result a different basename.")
          : fmt::format(FMT_STRING("Point {} at a different file."), file.option);
      throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Refusing to write output '{}' over the input file '{}'. {}"), file.path, *input, guidance));
    }
  }

  void refuseToOverwriteOutput(const std::vector<PlannedFile>& files)
  {
    const auto existing = std::find_if(files.begin(), files.end(), [](const PlannedFile& file) { return pathExists(file.path); });
    if (existing != files.end())
      throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Output file already exists: '{}'"), existing->path));
  }

} // namespace

void preflightOutputTargets(const Config& config, HigherOrderInput higherOrder)
{
  const auto files = plannedFiles(config, higherOrder);
  refuseToOverwriteInput(files, config);
  if (!config.overwriteOutput())
    refuseToOverwriteOutput(files);
}

} // namespace infomap
