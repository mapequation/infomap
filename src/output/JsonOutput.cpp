/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include <nlohmann/json.hpp>

#include "JsonRowWriter.h"
#include "JsonText.h"
#include "Output.h"
#include "OutputFile.h"
#include "OutputModuleLinks.h"
#include "OutputView.h"
#include "PerLevelCodelength.h"
#include "RunMetadata.h"
#include "RunMetadataJson.h"
#include "../config/Config.h"
#include "../config/OutputFormats.h"
#include "../network/StateNetwork.h"
#include "../utils/convert.h"
#include "../version.h"

#include <cmath>
#include <cstddef>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  using Json = nlohmann::ordered_json;

  // Rounded to the six digits that the text files have
  double sixDigits(double value)
  {
    if (!std::isfinite(value) || value == 0.0) {
      return value;
    }

    const auto magnitude = std::floor(std::log10(std::fabs(value)));
    const auto scale = std::pow(10.0, 5.0 - magnitude);
    if (!std::isfinite(scale) || scale == 0.0) {
      return value;
    }
    return std::round(value * scale) / scale;
  }

  // The object without its last brace, for the caller to write more fields and close
  void writeOpenObject(std::ostream& out, const Json& json)
  {
    const auto text = jsonText(json);
    out.write(text.data(), static_cast<std::streamsize>(text.size() - 1));
  }

  // The same facts about the run as the header of the text files has
  Json runJson(const PartitionResult& result, bool states)
  {
    const auto& config = result.config();
    const auto& run = result.run;

    Json json;
    json["version"] = std::string("v") + INFOMAP_VERSION;
    json["args"] = config.parsedString;
    json["startedAt"] = text::stringify(run.startDate);
    json["completedIn"] = run.elapsedTime.getElapsedTimeInSec();
    json["codelength"] = result.partition.getHierarchicalCodelength();
    json["seed"] = run.seed(config);
    if (config.trialOffset != 0)
      json["trialOffset"] = config.trialOffset;
    json["trials"] = run.codelengths.size();
    json["numTrials"] = config.numTrials;
    if (!run.identities.configFingerprint.empty())
      json["configFingerprint"] = run.identities.configFingerprint;
    if (run.identities.input.known())
      json["input"] = identityJson(run.identities.input);
    if (run.identities.clusterData.known())
      json["clusterData"] = identityJson(run.identities.clusterData);
    if (run.identities.metaData.known())
      json["metaData"] = identityJson(run.identities.metaData);

    json["numLevels"] = result.numLevels();
    json["numTopModules"] = result.tree().numTopModules();
    Json numModules = Json::array();
    for (const auto& level : perLevelCodelength(result.root()))
      numModules.push_back(level.numModules);
    json["numModules"] = std::move(numModules);
    json["relativeCodelengthSavings"] = result.partition.relativeCodelengthSavings();

    // As in the links of the .ftree file: undirdir is clustered, and its module links written, as directed
    json["directed"] = !config.isUndirectedClustering();
    json["flowModel"] = flowModelToString(config.flowModel);
    json["higherOrder"] = config.haveMemory();
    if (config.haveMemory())
      json["stateLevel"] = states;
    if (config.isBipartite())
      json["bipartiteStartId"] = result.network.bipartiteStartId();
    return json;
  }

  // The meta data of a node by its dimension, or null if it has none
  Json nodeMetaDataJson(const RunRecord& run, unsigned int nodeId)
  {
    Json json;
    const auto metaData = run.metaData.find(nodeId);
    if (metaData == run.metaData.end())
      return json;
    for (std::size_t i = 0; i < metaData->second.size(); ++i)
      json[std::to_string(i)] = std::to_string(metaData->second[i]);
    return json;
  }

  void writePhysicalNodes(OutputView& view, std::ostream& out)
  {
    JsonRowWriter node(out);
    view.forEachLeaf(1, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
      node.beginRow();
      node.field("path", row.path);
      node.field("name", row.name);
      node.field("flow", sixDigits(row.flow));
      node.field("mec", sixDigits(row.modularCentrality));
      node.field("id", row.physicalId);
      node.endRow();
    });
  }

  void writeNodes(const PartitionResult& result, OutputView& view, std::ostream& out, bool states)
  {
    const unsigned int numModuleLevels = result.tree().haveModules() ? result.numLevels() - 1 : 0;
    const auto modulesOfLeaves = view.multilevelModules(numModuleLevels, OutputLeafPolicy::HideBipartite);
    auto leafModules = modulesOfLeaves.cbegin();
    std::vector<unsigned int> modules { 1 };

    JsonRowWriter node(out);
    view.forEachLeaf(1, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
      if (numModuleLevels > 0) {
        modules.assign(leafModules, leafModules + numModuleLevels);
        leafModules += numModuleLevels;
      }

      node.beginRow();
      node.field("path", row.path);
      node.field("modules", modules);
      node.field("name", row.name);
      node.field("flow", sixDigits(row.flow));
      node.field("mec", sixDigits(row.modularCentrality));
      if (view.hasMetaData() && !states) {
        const auto metaData = nodeMetaDataJson(result.run, row.physicalId);
        if (!metaData.empty())
          node.field("metadata", metaData);
      }
      if (states) {
        node.field("stateId", row.stateId);
        if (view.isMultilayer())
          node.field("layerId", row.layerId);
      }
      node.field("id", row.physicalId);
      node.endRow();
    });
  }

  void writeModuleLinks(const OutputModuleLinks& links, std::ostream& out)
  {
    JsonRowWriter link(out);
    for (const auto& moduleLink : links) {
      link.beginRow();
      link.field("source", moduleLink.source);
      link.field("target", moduleLink.target);
      link.field("flow", sixDigits(moduleLink.flow));
      link.endRow();
    }
  }

  void writeModules(OutputView& view, std::ostream& out, bool writeLinks)
  {
    const char* separator = "";
    view.forEachModule([&](const OutputModuleRow& module) {
      Json json;
      json["path"] = module.path.empty() ? std::vector<unsigned int> { 0 } : module.path;
      json["enterFlow"] = sixDigits(module.enterFlow);
      json["exitFlow"] = sixDigits(module.exitFlow);
      json["numEdges"] = module.links.size();
      json["numChildren"] = module.numChildren;
      json["codelength"] = sixDigits(module.codelength);

      out << separator;
      separator = ",";
      writeOpenObject(out, json);
      if (writeLinks) {
        out << ",\"links\":[";
        writeModuleLinks(module.links, out);
        out << "]";
      }
      out << "}";
    });
  }

} // namespace

std::string writeJsonTree(const PartitionResult& result, const std::string& filename, bool states, bool writeLinks)
{
  return writeOutputFile(result, filename, OutputKind::Json, states, [&](std::ostream& out) {
    OutputView view(result, states);
    writeOpenObject(out, runJson(result, states));
    out << ",\"nodes\":[";
    if (view.isHigherOrderPhysicalLevel())
      writePhysicalNodes(view, out);
    else
      writeNodes(result, view, out, states);
    out << "],\"modules\":[";
    writeModules(view, out, writeLinks);
    out << "]}";
  });
}

std::string provenanceJson(const Config& config, const RunRecord& run)
{
  Json json;
  json["version"] = std::string("v") + INFOMAP_VERSION;
  json["args"] = config.parsedString;
  json["seed"] = run.seed(config);
  json["trialOffset"] = config.trialOffset;
  json["trials"] = run.codelengths.size();
  json["numTrials"] = config.numTrials;
  json["config"] = configJson(config);
  // The run's captured fingerprint when a run has happened, else computed from
  // the live config so a not-yet-run instance still reports what it would run.
  json["configFingerprint"] = run.identities.configFingerprint.empty() ? configFingerprint(config) : run.identities.configFingerprint;
  json["input"] = identityJson(run.identities.input);
  json["clusterData"] = identityJson(run.identities.clusterData);
  json["metaData"] = identityJson(run.identities.metaData);
  return jsonText(json);
}

} // namespace infomap
