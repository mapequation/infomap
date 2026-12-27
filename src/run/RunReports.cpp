/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunReports.h"
#include "RunResult.h"
#include "../core/InfomapBase.h"
#include "../io/OutputFormats.h"
#include "../io/RunMetadata.h"
#include "../io/SafeFile.h"
#include "../io/TrialResults.h"
#include "../utils/MemoryUsage.h"
#include "../utils/ThreadConfig.h"
#include "../utils/TimingRegistry.h"
#include "../version.h"

#include <string>

namespace infomap {

namespace {

  RunSummaryReport summaryReport(const RunResult& result, const InfomapBase& infomap)
  {
    const auto& network = infomap.network();
    RunSummaryReport report;
    report.version = INFOMAP_VERSION;
    report.codelength = result.bestCodelength;
    report.topModules = infomap.numTopModules();
    report.levels = result.bestNumLevels;
    report.trials = result.numTrials;
    report.bestTrial = result.bestTrialIndex + 1;
    report.autoStopped = result.stoppedEarly;
    report.haveFlowConvergence = network.haveFlowConvergence();
    report.flowConverged = network.flowConverged();
    report.flowIterations = network.flowIterations();
    report.flowError = network.flowError();
    report.flowRate = network.flowRate();
    report.flowAccelerated = network.flowAccelerated();
    report.trialCodelengths = infomap.codelengths();
    report.trialTopModules = result.numTopModules;
    return report;
  }

  RunTimingReport timingReport(const RunResult& result, bool includeMemory, const RunReportNetwork& network, const ThreadBudget& threadBudget, const TimingRegistry& timing)
  {
    RunTimingReport report;
    report.version = INFOMAP_VERSION;
#ifdef _OPENMP
    report.openmp = true;
    report.threadsRequested = threadBudget.threads;
    report.threadSource = threadSourceName(threadBudget.source);
#else
    static_cast<void>(threadBudget);
#endif
    report.threadsUsed = result.threadsUsed;
    report.network = network;
    report.timing = timing.phases();
    report.trials = timing.trials();
    report.includeMemory = includeMemory;
    if (includeMemory)
      report.memory = currentMemoryReport(network.nodes, network.links);
    return report;
  }

  RunIdentities runIdentities(const InfomapBase& infomap)
  {
    RunIdentities identities;
    identities.input = infomap.inputIdentity();
    identities.clusterData = infomap.clusterDataIdentity();
    identities.metaData = infomap.metaDataIdentity();
    identities.configFingerprint = infomap.runConfigFingerprint();
    return identities;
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
  // also when --print-all-trials is off. With that option the file may be there already.
  // Returns its path as the trial results give it.
  std::string writeBestTree(InfomapBase& infomap, const std::string& basename, bool states, TimingRegistry& timing)
  {
    const auto& config = infomap.getConfig();
    const auto path = outputFilenameForResultKey(states ? basename + "_states" : basename, "tree");
    if (config.overwriteOutput() || !pathExists(path)) {
      auto outputTimer = timing.scope("output_s");
      infomap.writeTree(path, states);
    }
    return relativeToResultsFile(path, config.trialResultsPath);
  }

  void writeTrialResults(const RunResult& result, InfomapBase& infomap, TimingRegistry& timing)
  {
    const auto& config = infomap.getConfig();
    TrialResultsFile file;
    // The identity that the run captured. The file may have changed since, and a network that
    // the bindings read has no file name in the settings.
    file.networkFingerprint = infomap.inputIdentity().hash;
    file.configFingerprint = infomap.runConfigFingerprint();
    file.infomapVersion = INFOMAP_VERSION;
    file.baseSeed = infomap.baseSeed();
    file.trialOffset = config.trialOffset;
    file.numTrials = config.numTrials;

    unsigned int trialIndex = 0;
    for (const auto& record : timing.trials()) {
      const auto globalTrialIndex = config.trialOffset + trialIndex++;
      if (!record.valid)
        continue;
      TrialResultEntry entry;
      entry.trial = globalTrialIndex;
      entry.seed = record.seed;
      entry.codelength = record.codelength;
      entry.numTopModules = record.topModules;
      entry.numLevels = record.numLevels;
      entry.thread = record.thread;
      entry.timeSec = record.timeSec;
      file.trials.push_back(entry);
    }

    if (config.printTree && !config.noFileOutput) {
      const auto bestTrial = config.trialOffset + result.bestTrialIndex + 1;
      const auto basename = config.outDirectory + config.outName + "_trial_" + std::to_string(bestTrial);
      file.bestTreeFile = writeBestTree(infomap, basename, false, timing);
      // The physical tree of a higher-order network is a projection, where a node can be in
      // several modules. Only the tree of the states holds the partition that was found.
      if (config.haveMemory())
        file.bestStatesTreeFile = writeBestTree(infomap, basename, true, timing);
    }

    writeJsonReport(config.trialResultsPath, serializeTrialResults(file), config.overwriteOutput());
  }

} // namespace

void writeRunReports(const RunResult& result, InfomapBase& infomap, const RunReportNetwork& network, const ThreadBudget& threadBudget, TimingRegistry& timing)
{
  const auto& config = infomap.getConfig();
  if (!config.summaryJsonPath.empty())
    writeJsonReport(config.summaryJsonPath, runSummaryReportJson(summaryReport(result, infomap)), config.overwriteOutput());
  if (!config.timingJsonPath.empty())
    writeJsonReport(config.timingJsonPath, runTimingReportJson(timingReport(result, config.memoryReport, network, threadBudget, timing)), config.overwriteOutput());
  if (!config.runManifestPath.empty())
    writeJsonReport(config.runManifestPath, runManifestJson(config, runIdentities(infomap)), config.overwriteOutput());
  if (!config.trialResultsPath.empty())
    writeTrialResults(result, infomap, timing);
}

} // namespace infomap
