/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputPlan.h"
#include "Config.h"

#include <utility>

namespace infomap {

namespace {

  // A format for the partition. The files with the state nodes have "_states" after the key.
  struct PartitionFormat {
    bool Config::* isAskedFor;
    OutputKind kind;
    const char* resultKey;
    const char* label;
  };

  // In the order that they are written
  constexpr PartitionFormat partitionFormats[] = {
    { &Config::printTree, OutputKind::Tree, "tree", "tree" },
    { &Config::printFlowTree, OutputKind::FlowTree, "ftree", "flow tree" },
    { &Config::printNewick, OutputKind::Newick, "newick", "Newick tree" },
    { &Config::printJson, OutputKind::Json, "json", "JSON tree" },
    { &Config::printCsv, OutputKind::Csv, "csv", "CSV tree" },
    { &Config::printClu, OutputKind::Clu, "clu", "node modules" },
  };

  class ArtifactList {
  public:
    explicit ArtifactList(std::string basename) : m_basename(std::move(basename)) {}

    void add(OutputKind kind, const std::string& resultKey, const std::string& label, bool states = false)
    {
      m_artifacts.push_back({ resultKey, label, outputFilenameForResultKey(m_basename, resultKey), kind, states });
    }

    std::vector<OutputArtifact> take() { return std::move(m_artifacts); }

  private:
    std::string m_basename;
    std::vector<OutputArtifact> m_artifacts;
  };

  void addPartitionFiles(ArtifactList& artifacts, const Config& config)
  {
    for (const auto& format : partitionFormats) {
      if (!(config.*format.isAskedFor))
        continue;
      const std::string resultKey = format.resultKey;
      const std::string label = format.label;
      if (config.printStates()) {
        artifacts.add(format.kind, resultKey, "physical " + label);
        artifacts.add(format.kind, resultKey + "_states", "state " + label, true);
      } else {
        artifacts.add(format.kind, resultKey, label);
      }
    }
  }

  void addNetworkFiles(ArtifactList& artifacts, const Config& config)
  {
    if (config.printStateNetwork)
      artifacts.add(OutputKind::StateNetwork, "states", "state network", true);
    if (config.printPajekNetwork && config.printStates())
      artifacts.add(OutputKind::PajekNetwork, "states_as_physical", "state network as Pajek");
    else if (config.printPajekNetwork)
      artifacts.add(OutputKind::PajekNetwork, "net", "Pajek network");
  }

  void addFlowNetworkFile(ArtifactList& artifacts, const Config& config)
  {
    if (config.printFlowNetwork && config.printStates())
      artifacts.add(OutputKind::FlowNetwork, "flow_as_physical", "flow state network as Pajek", true);
    else if (config.printFlowNetwork)
      artifacts.add(OutputKind::FlowNetwork, "flow", "flow network");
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
    addNetworkFiles(artifacts, config);
    break;
  case OutputPhase::AfterFlow:
    addFlowNetworkFile(artifacts, config);
    break;
  case OutputPhase::AfterPartition:
    addPartitionFiles(artifacts, config);
    break;
  }
  return artifacts.take();
}

std::vector<ReportArtifact> planReportArtifacts(const Config& config)
{
  std::vector<ReportArtifact> reports;
  const auto add = [&reports](const char* resultKey, const std::string& path, const char* option) {
    if (!path.empty() && path != "-")
      reports.push_back({ resultKey, path, option });
  };
  add("summary_json", config.summaryJsonPath, "--summary-json");
  add("timing_json", config.timingJsonPath, "--timing-json");
  add("run_manifest", config.runManifestPath, "--manifest-json");
  add("trial_results", config.trialResultsPath, "--trial-results");
  return reports;
}

} // namespace infomap
