/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include <nlohmann/json.hpp>

#include "RunReports.h"
#include "RunResult.h"
#include "../config/OutputFormats.h"
#include "../flow/NetworkFlow.h"
#include "../output/JsonText.h"
#include "../output/Output.h"
#include "../output/OutputPlan.h"
#include "../output/PartitionResult.h"
#include "../output/RunMetadata.h"
#include "../utils/FileSystem.h"
#include "../utils/SafeFile.h"
#include "../utils/Log.h"
#include "../utils/MemoryUsage.h"
#include "../utils/ThreadConfig.h"
#include "../utils/TimingRegistry.h"
#include "../version.h"

#include <cmath>
#include <ios>
#include <string>
#include <utility>

namespace infomap {

namespace {

  using Json = nlohmann::ordered_json;

  void writeReport(const std::string& path, const std::string& text, const Config& config)
  {
    if (isStandardOutput(path)) {
      Log::getOutputStream() << text;
      return;
    }
    SafeOutFile file(path, std::ios_base::out, config.overwriteOutput());
    file << text;
    file.commit();
  }

  void writeReport(const std::string& path, const Json& json, const Config& config) { writeReport(path, jsonText(json) + '\n', config); }

  // How the power iteration went. If it failed, the flow is not the stationary distribution of
  // the network, and that goes for every codelength too.
  Json flowSummary(const FlowConvergence& convergence)
  {
    Json flow;
    flow["converged"] = convergence.converged;
    flow["iterations"] = convergence.iterations;
    flow["error"] = convergence.error;
    // How slowly the walk mixes. There is no rate if no step was measured.
    flow["rate"] = std::isfinite(convergence.rate) ? Json(convergence.rate) : Json(nullptr);
    flow["accelerated"] = convergence.acceleratedIterations > 0;
    return flow;
  }

  Json summaryReport(const RunResult& result, const PartitionResult& best)
  {
    Json json;
    json["version"] = INFOMAP_VERSION;
    json["codelength"] = result.bestCodelength;
    json["top_modules"] = best.tree().numTopModules();
    json["levels"] = result.bestNumLevels;
    json["trials"] = result.numTrials();
    json["best_trial"] = result.bestTrialIndex + 1;
    json["auto_stopped"] = result.stoppedEarly;
    if (best.run.flowConvergence.haveIteration)
      json["flow"] = flowSummary(best.run.flowConvergence);

    json["trial_codelengths"] = Json::array();
    json["trial_top_modules"] = Json::array();
    for (const auto& trial : result.trials) {
      json["trial_codelengths"].push_back(trial.codelength);
      json["trial_top_modules"].push_back(trial.numTopModules);
    }
    return json;
  }

  Json memoryReport(const NetworkSize& network)
  {
    const auto bytes = static_cast<double>(peakRssBytes());
    Json memory;
    memory["rss_peak_mb"] = bytes / (1024.0 * 1024.0);
    if (network.nodes > 0)
      memory["bytes_per_node"] = bytes / static_cast<double>(network.nodes);
    if (network.links > 0)
      memory["bytes_per_link"] = bytes / static_cast<double>(network.links);
    return memory;
  }

  Json timingReport(const RunResult& result, bool includeMemory, const TimingRegistry& timing)
  {
    Json json;
    json["version"] = INFOMAP_VERSION;
#ifdef _OPENMP
    json["openmp"] = true;
    json["threads_requested"] = result.threads.threads;
    json["threads_used"] = result.numThreadsUsed;
    json["thread_source"] = threadSourceName(result.threads.source);
#else
    json["openmp"] = false;
    json["threads_requested"] = 1;
    json["threads_used"] = result.numThreadsUsed;
    json["thread_source"] = "serial";
#endif
    json["network"] = { { "nodes", result.network.nodes }, { "links", result.network.links }, { "directed", result.network.directed } };

    for (const auto& phase : timing.phases())
      json["timing"][phase.first] = phase.second;

    json["trials"] = Json::array();
    for (unsigned int i = 0; i < result.numTrials(); ++i) {
      const auto& trial = result.trials[i];
      json["trials"].push_back({ { "trial", i + 1 },
                                 { "thread", trial.thread },
                                 { "seed", trial.seed },
                                 { "time_s", trial.seconds },
                                 { "codelength", trial.codelength },
                                 { "top_modules", trial.numTopModules },
                                 { "num_levels", trial.numLevels } });
    }
    if (includeMemory)
      json["memory"] = memoryReport(result.network);
    return json;
  }

  // The path to a tree file as the trial results give it: relative to the directory of the
  // results file if the tree lies under it, so that the two can be moved together. Any other
  // path is relative to the working directory already.
  std::string relativeToResultsFile(const std::string& path, const std::string& resultsPath)
  {
    const auto directory = resultsPath.substr(0, resultsPath.find_last_of("/\\") + 1);
    const bool isUnderDirectory = !directory.empty() && path.compare(0, directory.size(), directory) == 0;
    return isUnderDirectory ? path.substr(directory.size()) : path;
  }

  // Write the best tree for infomap.merge to read, under a name with the number of the trial,
  // also when --print-all-trials is off. With that option the run has written the file already.
  // Returns its path as the trial results give it.
  std::string writeBestTree(PartitionResult best, const std::string& basename, bool states, TimingRegistry& timing)
  {
    const auto path = outputFilename(basename, outputFormat(OutputKind::Tree).partitionFile(states));
    best.replacesOwnFiles = writesAllTrials(best.config());
    auto outputTimer = timing.scope("output_s");
    writeTree(best, path, states);
    return relativeToResultsFile(path, best.config().trialResultsPath);
  }

  // The paths of the trees of the best trial, which are written for it, or none with no trees
  void addBestTreeFiles(Json& json, const RunResult& result, const PartitionResult& best, TimingRegistry& timing)
  {
    const auto& config = best.config();
    json["best_tree_file"] = "";
    if (!config.printTree || config.noFileOutput)
      return;
    const auto basename = outputBasename(config, config.trialOffset + result.bestTrialIndex + 1);
    json["best_tree_file"] = writeBestTree(best, basename, false, timing);
    // The physical tree of a higher-order network is a projection, where a node can be in
    // several modules. Only the tree of the states holds the partition that was found.
    if (config.haveMemory())
      json["best_states_tree_file"] = writeBestTree(best, basename, true, timing);
  }

  Json trialResults(const RunResult& result, const PartitionResult& best, TimingRegistry& timing)
  {
    const auto& config = best.config();
    Json json;
    // The identity that the run captured. The file may have changed since, and a network that
    // the bindings read has no file name in the settings.
    json["network_fingerprint"] = best.run.identities.input.hash;
    json["config_fingerprint"] = best.run.identities.configFingerprint;
    json["infomap_version"] = INFOMAP_VERSION;
    json["base_seed"] = best.run.seed(config);
    json["trial_offset"] = config.trialOffset;
    json["num_trials"] = config.numTrials;

    addBestTreeFiles(json, result, best, timing);

    json["trials"] = Json::array();
    for (unsigned int i = 0; i < result.numTrials(); ++i) {
      const auto& trial = result.trials[i];
      json["trials"].push_back({ { "trial", config.trialOffset + i }, // From 0 over all the runs to merge
                                 { "seed", trial.seed },
                                 { "codelength", trial.codelength },
                                 { "num_top_modules", trial.numTopModules },
                                 { "num_levels", trial.numLevels },
                                 { "thread", trial.thread },
                                 { "time_s", trial.seconds } });
    }
    return json;
  }

} // namespace

void writeRunReports(const RunResult& result, const PartitionResult& best, TimingRegistry& timing)
{
  const auto& config = best.config();
  if (!config.summaryJsonPath.empty())
    writeReport(config.summaryJsonPath, summaryReport(result, best), config);
  if (!config.timingJsonPath.empty())
    writeReport(config.timingJsonPath, timingReport(result, config.memoryReport, timing), config);
  if (!config.runManifestPath.empty())
    writeReport(config.runManifestPath, runManifestJson(config, best.run.identities), config);
  if (!config.trialResultsPath.empty())
    writeReport(config.trialResultsPath, trialResults(result, best, timing), config);
}

} // namespace infomap
