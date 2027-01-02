/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputArtifacts.h"
#include "../config/Config.h"
#include "NetworkOutput.h"
#include "Output.h"
#include "PartitionResult.h"
#include "../config/OutputFormats.h"
#include "../network/Network.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  std::pair<std::string, std::string> splitExtension(const std::string& filename)
  {
    const auto slashPos = filename.find_last_of("/\\");
    const auto dotPos = filename.find_last_of('.');
    if (dotPos == std::string::npos || (slashPos != std::string::npos && dotPos < slashPos)) {
      return { filename, "" };
    }
    return { filename.substr(0, dotPos), filename.substr(dotPos + 1) };
  }

  // One line for the files that differ only in their extension: name.{tree,clu}
  std::vector<std::string> summarizeOutputFiles(const std::vector<OutputArtifact>& artifacts)
  {
    std::vector<std::pair<std::string, std::vector<std::string>>> groups;
    for (const auto& artifact : artifacts) {
      const auto parts = splitExtension(artifact.filename);
      auto it = std::find_if(groups.begin(), groups.end(), [&parts](const std::pair<std::string, std::vector<std::string>>& group) {
        return group.first == parts.first;
      });
      if (it == groups.end()) {
        groups.push_back({ parts.first, { parts.second } });
      } else {
        it->second.push_back(parts.second);
      }
    }

    std::vector<std::string> summaries;
    summaries.reserve(groups.size());
    for (const auto& group : groups) {
      if (group.second.size() == 1) {
        summaries.push_back(group.second.front().empty() ? group.first : fmt::format(FMT_STRING("{}.{}"), group.first, group.second.front()));
        continue;
      }
      summaries.push_back(fmt::format(FMT_STRING("{}.{{{}}}"), group.first, text::stringify(group.second, ",")));
    }
    return summaries;
  }

  void writeArtifact(const Network& network, const NetworkFlow& flow, const Config& config, const OutputArtifact& artifact)
  {
    switch (artifact.kind) {
    case OutputKind::StateNetwork:
      writeStateNetwork(network, config, artifact.filename);
      break;
    case OutputKind::PajekNetwork:
      writePajekNetwork(network, config, artifact.filename);
      break;
    case OutputKind::FlowNetwork:
      writePajekNetwork(network, config, artifact.filename, &flow);
      break;
    default:
      throw std::logic_error("Output artifact is not a network result");
    }
  }

  void writeArtifact(const PartitionResult& result, const OutputArtifact& artifact)
  {
    switch (artifact.kind) {
    case OutputKind::Tree:
      writeTree(result, artifact.filename, artifact.states);
      break;
    case OutputKind::FlowTree:
      writeFlowTree(result, artifact.filename, artifact.states);
      break;
    case OutputKind::Newick:
      writeNewickTree(result, artifact.filename, artifact.states);
      break;
    case OutputKind::Json:
      writeJsonTree(result, artifact.filename, artifact.states, false);
      break;
    case OutputKind::Csv:
      writeCsvTree(result, artifact.filename, artifact.states);
      break;
    case OutputKind::Clu:
      writeClu(result, artifact.filename, artifact.states, result.config().cluLevel);
      break;
    default:
      throw std::logic_error("Output artifact is not a modular result");
    }
  }

  void printWritten(const OutputArtifact& artifact)
  {
    Console().status("Output", fmt::format(FMT_STRING("{} -> {}"), artifact.label, artifact.filename));
  }

} // namespace

void writeNetworkArtifacts(const Network& network, const NetworkFlow& flow, const Config& config, OutputPhase phase)
{
  for (const auto& artifact : planOutputArtifacts(config, phase)) {
    writeArtifact(network, flow, config, artifact);
    printWritten(artifact);
  }
}

void writeResultArtifacts(const PartitionResult& result, unsigned int trial)
{
  const auto artifacts = planOutputArtifacts(result.config(), OutputPhase::AfterPartition, trial);
  for (const auto& artifact : artifacts)
    writeArtifact(result, artifact);

  if (artifacts.size() == 1) {
    printWritten(artifacts.front());
    return;
  }
  for (const auto& summary : summarizeOutputFiles(artifacts))
    Console().status("Output", summary);
}

} // namespace infomap
