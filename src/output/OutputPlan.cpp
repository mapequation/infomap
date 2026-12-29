/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputPlan.h"
#include "../utils/FileSystem.h"
#include "../config/Config.h"

#include <utility>

namespace infomap {

namespace {

  // In the order that they are written
  constexpr OutputKind partitionKinds[] = {
    OutputKind::Tree,
    OutputKind::FlowTree,
    OutputKind::Newick,
    OutputKind::Json,
    OutputKind::Csv,
    OutputKind::Clu,
  };

  class ArtifactList {
  public:
    explicit ArtifactList(std::string basename) : m_basename(std::move(basename)) {}

    void add(OutputKind kind, const OutputFileFormat& file, const std::string& label)
    {
      m_artifacts.push_back({ file.resultKey, label, outputFilename(m_basename, file), kind, file.states });
    }

    std::vector<OutputArtifact> take() { return std::move(m_artifacts); }

  private:
    std::string m_basename;
    std::vector<OutputArtifact> m_artifacts;
  };

  void addPartitionFiles(ArtifactList& artifacts, const Config& config)
  {
    for (const auto kind : partitionKinds) {
      const auto& format = outputFormat(kind);
      if (!(config.*format.setting))
        continue;
      if (config.printStates()) {
        artifacts.add(kind, format.partitionFile(false), "physical " + format.label);
        artifacts.add(kind, format.partitionFile(true), "state " + format.label);
      } else {
        artifacts.add(kind, format.partitionFile(false), format.label);
      }
    }
  }

  // The first file of the format, or for a higher-order network the second with its state nodes as nodes
  void addNetworkFile(ArtifactList& artifacts, const Config& config, OutputKind kind, const std::string& higherOrderLabel)
  {
    const auto& format = outputFormat(kind);
    if (!(config.*format.setting))
      return;
    if (config.printStates())
      artifacts.add(kind, format.files.at(1), higherOrderLabel);
    else
      artifacts.add(kind, format.files.front(), format.label);
  }

  void addStateNetworkFile(ArtifactList& artifacts, const Config& config)
  {
    const auto& format = outputFormat(OutputKind::StateNetwork);
    if (config.*format.setting)
      artifacts.add(format.kind, format.files.front(), format.label);
  }

} // namespace

std::string outputBasename(const Config& config, unsigned int trial)
{
  const auto basename = config.outDirectory + config.outName;
  return trial == 0 ? basename : basename + "_trial_" + std::to_string(trial);
}

std::vector<OutputArtifact> planOutputArtifacts(const Config& config, OutputPhase phase, unsigned int trial)
{
  if (config.noFileOutput)
    return {};

  ArtifactList artifacts(outputBasename(config, trial));
  switch (phase) {
  case OutputPhase::BeforeFlow:
    addStateNetworkFile(artifacts, config);
    addNetworkFile(artifacts, config, OutputKind::PajekNetwork, "state network as Pajek");
    break;
  case OutputPhase::AfterFlow:
    addNetworkFile(artifacts, config, OutputKind::FlowNetwork, "flow state network as Pajek");
    break;
  case OutputPhase::AfterPartition:
    addPartitionFiles(artifacts, config);
    break;
  }
  return artifacts.take();
}

bool writesAllTrials(const Config& config) { return config.printAllTrials && config.numTrials > 1; }

std::vector<ReportArtifact> planReportArtifacts(const Config& config)
{
  std::vector<ReportArtifact> reports;
  const auto add = [&reports](const char* resultKey, const std::string& path, const char* option) {
    if (!path.empty() && !isStandardOutput(path))
      reports.push_back({ resultKey, path, option });
  };
  add("summary_json", config.summaryJsonPath, "--summary-json");
  add("timing_json", config.timingJsonPath, "--timing-json");
  add("run_manifest", config.runManifestPath, "--manifest-json");
  add("trial_results", config.trialResultsPath, "--trial-results");
  return reports;
}

} // namespace infomap
