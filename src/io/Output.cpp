/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include <nlohmann/json.hpp>

#include "Output.h"
#include "OutputView.h"
#include "PartitionResult.h"
#include "PerLevelCodelength.h"
#include "RowBuffer.h"
#include "RunMetadata.h"
#include "../network/StateNetwork.h"
#include "SafeFile.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  using Json = nlohmann::ordered_json;

  double jsonOutputNumber(double value)
  {
    if (!std::isfinite(value) || value == 0.0) {
      return value;
    }

    constexpr auto precision = 6;
    const auto magnitude = std::floor(std::log10(std::fabs(value)));
    const auto scale = std::pow(10.0, precision - 1 - magnitude);
    if (!std::isfinite(scale) || scale == 0.0) {
      return value;
    }
    return std::round(value * scale) / scale;
  }

  Json modulePathJson(const std::string& path)
  {
    Json json = Json::array();
    if (path.empty()) {
      json.push_back(0);
      return json;
    }

    unsigned int value = 0;
    bool hasDigit = false;
    for (const auto ch : path) {
      if (ch >= '0' && ch <= '9') {
        value = value * 10 + static_cast<unsigned int>(ch - '0');
        hasDigit = true;
      } else if (ch == ',' && hasDigit) {
        json.push_back(value);
        value = 0;
        hasDigit = false;
      } else {
        throw std::logic_error("Invalid module path: " + path);
      }
    }
    if (!hasDigit) {
      throw std::logic_error("Invalid module path: " + path);
    }
    json.push_back(value);
    return json;
  }

  void writeJsonObjectPrefix(std::ostream& outStream, const Json& json)
  {
    const auto dumped = json.dump();
    outStream << dumped.substr(0, dumped.size() - 1);
  }

  // Writes the objects of the long arrays directly as text, in the format that Json
  // writes. Building a Json object for each of them takes longer than writing it.
  class JsonRowWriter {
  public:
    explicit JsonRowWriter(std::ostream& outStream) : m_outStream(outStream) {}

    void beginRow()
    {
      m_row += m_firstRow ? "{" : ",{";
      m_firstRow = false;
      m_firstField = true;
    }

    void endRow()
    {
      m_row += '}';
      m_outStream.write(m_row.data(), static_cast<std::streamsize>(m_row.size()));
      m_row.clear();
    }

    void field(const char* key, unsigned int value)
    {
      writeKey(key);
      write(value);
    }

    void field(const char* key, double value)
    {
      writeKey(key);
      if (!std::isfinite(value)) {
        m_row += "null";
        return;
      }
      std::array<char, 64> buffer {};
      m_row.append(buffer.data(), nlohmann::detail::to_chars(buffer.data(), buffer.data() + buffer.size(), value));
    }

    void field(const char* key, const std::string& value)
    {
      writeKey(key);
      const bool isPlain = std::all_of(value.begin(), value.end(), [](char c) { return c >= ' ' && c <= '~' && c != '"' && c != '\\'; });
      if (isPlain)
        m_row.append(1, '"').append(value).append(1, '"');
      else
        m_row += Json(value).dump();
    }

    void field(const char* key, const std::vector<unsigned int>& values)
    {
      writeKey(key);
      m_row += '[';
      for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0)
          m_row += ',';
        write(values[i]);
      }
      m_row += ']';
    }

    void field(const char* key, const Json& value)
    {
      writeKey(key);
      m_row += value.dump();
    }

  private:
    void writeKey(const char* key)
    {
      if (!m_firstField)
        m_row += ',';
      m_firstField = false;
      m_row.append(1, '"').append(key).append("\":");
    }

    void write(unsigned int value)
    {
      const fmt::format_int digits(value);
      m_row.append(digits.data(), digits.size());
    }

    std::ostream& m_outStream;
    std::string m_row;
    bool m_firstRow = true;
    bool m_firstField = true;
  };

} // namespace

static std::string getOutputFilename(const PartitionResult& result, const std::string& filename, const std::string& ext, bool states)
{
  if (!filename.empty()) {
    return filename;
  }

  auto defaultFilename = result.config().outDirectory + result.config().outName;

  if (result.config().haveMemory() && states) {
    defaultFilename += "_states";
  }

  return defaultFilename + ext;
}

static std::string getOutputFileHeader(const PartitionResult& result, bool states)
{
  const auto& run = result.run;
  std::string bipartiteInfo = fmt::format(FMT_STRING("\n# bipartite start id {}"), result.network.bipartiteStartId());
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  std::string lossyInfo;
  if (result.config().lossy) {
    const auto noise = result.partition.noiseTopModules();
    std::string noiseStr;
    for (std::size_t i = 0; i < noise.size(); ++i)
      noiseStr += (i ? " " : "") + std::to_string(noise[i]);
    lossyInfo = fmt::format(FMT_STRING("\n# lossy lambda {:g} J {:g} rate {:g} distortion {:g} one-level lossless {:g}"
                                       "\n# noise modules {} of {}: {}"),
                            result.config().lossyLambda,
                            result.partition.getHierarchicalCodelength(),
                            result.partition.objective().getLossyRate(),
                            result.partition.objective().getLossyDistortion(),
                            result.partition.objective().getOneLevelLossless(),
                            noise.size(),
                            result.partition.numTopModules(),
                            noiseStr.empty() ? "(none)" : noiseStr);
  }
#else
  std::string lossyInfo;
#endif
  // Input identity next to the codelength, so a published artifact says which
  // file (and which seed, above) produced it (#1026). Omitted lines mean the
  // file is unknown: an in-memory network, or an option not used.
  std::string provenanceInfo;
  if (run.identities.input.known())
    provenanceInfo += fmt::format(FMT_STRING("\n# input fingerprint {} ({} bytes)"), run.identities.input.hash, run.identities.input.size);
  if (run.identities.clusterData.known())
    provenanceInfo += fmt::format(FMT_STRING("\n# cluster data fingerprint {}"), run.identities.clusterData.hash);
  if (run.identities.metaData.known())
    provenanceInfo += fmt::format(FMT_STRING("\n# meta data fingerprint {}"), run.identities.metaData.hash);
  if (!run.identities.configFingerprint.empty())
    provenanceInfo += fmt::format(FMT_STRING("\n# config fingerprint {}"), run.identities.configFingerprint);
  return fmt::format(FMT_STRING("# v{}\n"
                                "# ./Infomap {}\n"
                                "# started at {}\n"
                                "# completed in {:g} s\n"
                                "# trials {} of {}\n"
                                "# seed {}{}\n"
                                "# partitioned into {} levels with {} top modules\n"
                                "# codelength {:g} bits\n"
                                "# relative codelength savings {:g}%\n"
                                "# flow model {}"),
                     INFOMAP_VERSION,
                     result.config().parsedString,
                     io::stringify(run.startDate),
                     run.elapsedTime.getElapsedTimeInSec(),
                     // Trials that actually produced this tree, against the budget that
                     // was asked for. An interrupted run leaves a complete, well-formed
                     // best-of-k artifact whose command line claims the full budget, and
                     // nothing else in the file said otherwise -- a pipeline collecting
                     // *.tree could not tell a 500-trial search from an aborted one
                     // (#906). Written on every artifact, so it needs no rewriting at
                     // interrupt time, when doing work is least reliable.
                     run.codelengths.size(),
                     result.config().numTrials,
                     // The effective seed, not whatever the user typed: the header
                     // echoes parsedString, so a run on the default seed published
                     // artifacts from which the one parameter reproducibility hinges
                     // on was unrecoverable (#1026). Per-trial seeds derive from
                     // base + offset + i, so the offset is part of the answer and is
                     // written when a shard is not the first.
                     run.seed(result.config()),
                     result.config().trialOffset == 0 ? std::string() : fmt::format(FMT_STRING(" offset {}"), result.config().trialOffset),
                     result.partition.maxTreeDepth(),
                     result.partition.numTopModules(),
                     result.partition.getHierarchicalCodelength(),
                     result.partition.relativeCodelengthSavings() * 100,
                     flowModelToString(result.config().flowModel))
      + provenanceInfo
      + (result.config().haveMemory() ? "\n# higher order" : "")
      + (result.config().haveMemory() ? states ? "\n# state level" : "\n# physical level" : "")
      + (result.network.isBipartite() ? bipartiteInfo : "")
      + lossyInfo;
}

std::string writeClu(const PartitionResult& result, const std::string& filename, bool states, int moduleIndexLevel)
{
  auto outputFilename = getOutputFilename(result, filename, ".clu", states);
  SafeOutFile outFile { outputFilename, std::ios_base::out, result.config().overwriteOutput() };
  OutputView view(result, states);

  outFile << std::setprecision(9);
  outFile << getOutputFileHeader(result, states) << "\n";
  outFile << "# module level " << moduleIndexLevel << "\n";
  outFile << std::resetiosflags(std::ios::floatfield) << std::setprecision(6);

  if (states) {
    outFile << "# " << view.nodeIdHeaderName() << " module flow node_id";
    if (view.isMultilayer())
      outFile << " layer_id";
    outFile << '\n';
  } else {
    outFile << "# " << view.nodeIdHeaderName() << " module flow\n";
  }

  RowBuffer rows(outFile);
  view.forEachLeaf(moduleIndexLevel, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
    if (states) {
      rows << row.stateId << " " << row.moduleId << " " << row.flow << " " << row.physicalId;
      if (view.isMultilayer())
        rows << " " << row.layerId;
      rows << "\n";
    } else {
      rows << row.physicalId << " " << row.moduleId << " " << row.flow << "\n";
    }
  });
  rows.flush();
  outFile.commit();
  return outputFilename;
}

static void writeTree(const PartitionResult& result, std::ostream& outStream, bool states, OutputLeafPolicy leafPolicy)
{
  auto oldPrecision = outStream.precision();
  OutputView view(result, states);
  outStream << std::setprecision(9);
  outStream << getOutputFileHeader(result, states) << "\n";
  outStream << std::setprecision(6);

  if (states) {
    outStream << "# path flow name " << view.nodeIdHeaderName() << " node_id";
    if (view.isMultilayer())
      outStream << " layer_id";
    outStream << '\n';
  } else {
    outStream << "# path flow name " << view.nodeIdHeaderName() << "\n";
  }

  RowBuffer rows(outStream);
  view.forEachLeaf(1, leafPolicy, [&](const OutputLeafRow& row) {
    rows << row.path << " " << row.flow << " \"" << row.name << "\" ";

    if (states) {
      rows << row.stateId << " " << row.physicalId;
      if (view.isMultilayer())
        rows << " " << row.layerId;
      rows << '\n';
    } else {
      rows << row.physicalId << '\n';
    }
  });

  rows.flush();
  outStream.precision(oldPrecision);
}

static void writeTreeLinks(const PartitionResult& result, std::ostream& outStream, bool states)
{
  auto oldPrecision = outStream.precision();
  outStream << std::setprecision(6);

  OutputView view(result, states);

  // Follow the clustering, not the flow: under --flow-model undirdir the flow is
  // undirected but the rows are directed flows, like the enter/exit flow beside them.
  const bool undirected = result.config().isUndirectedClustering();
  outStream << "*Links " << (undirected ? "undirected" : "directed") << "\n";
  if (undirected)
    outStream << "# link flow is both directions combined, one row per module pair\n";
  outStream << "#*Links path enterFlow exitFlow numEdges numChildren\n";

  RowBuffer rows(outStream);
  view.forEachModule([&](const OutputModuleRow& module) {
    rows << "*Links " << module.linkPathLabel << " " << module.enterFlow << " " << module.exitFlow << " " << static_cast<unsigned int>(module.links.size()) << " " << module.numChildren << "\n";

    for (const auto& link : module.links)
      rows << link.first.first << ' ' << link.first.second << ' ' << link.second << '\n';
  });
  rows.flush();

  outStream.precision(oldPrecision);
}

static void writeNewickTree(const PartitionResult& result, std::ostream& outStream, bool states)
{
  auto oldPrecision = outStream.precision();
  OutputView view(result, states);
  outStream << std::setprecision(6);

  auto isRoot = true;
  unsigned int lastDepth = 0;
  std::vector<double> flowStack;

  RowBuffer rows(outStream);
  auto writeNewickNode = [&](const OutputTreeRow& row) {
    const auto& node = row.node;
    const auto depth = row.depth;
    if (depth > lastDepth || isRoot) {
      rows << "(";
      flowStack.push_back(row.flow);
      if (node.isLeaf())
        rows << view.leafId(row) << ":" << row.flow;
    } else if (depth == lastDepth) {
      rows << ",";
      flowStack[flowStack.size() - 1] = row.flow;
      if (node.isLeaf()) {
        rows << view.leafId(row) << ":" << row.flow;
      }
    } else {
      // depth < lastDepth
      while (flowStack.size() > depth + 1) {
        flowStack.pop_back();
        rows << "):" << flowStack.back();
      }
      flowStack[flowStack.size() - 1] = row.flow;
      rows << ",";
    }
    lastDepth = depth;
    isRoot = false;
  };

  view.forEachTreeNode(writeNewickNode);
  while (flowStack.size() > 1) {
    flowStack.pop_back();
    rows << "):" << flowStack.back();
  }
  rows << ");\n";
  rows.flush();
  outStream.precision(oldPrecision);
}

static void writeJsonTree(const PartitionResult& result, std::ostream& outStream, bool states, bool writeLinks)
{
  OutputView view(result, states);
  const auto& run = result.run;

  Json json;
  json["version"] = std::string("v") + INFOMAP_VERSION;
  json["args"] = result.config().parsedString;
  json["startedAt"] = io::stringify(run.startDate);
  json["completedIn"] = run.elapsedTime.getElapsedTimeInSec();
  json["codelength"] = result.partition.getHierarchicalCodelength();
  // See the text header: the effective seed, and the trial counts the text header
  // has had since #906 but this output never carried (#1026).
  json["seed"] = run.seed(result.config());
  if (result.config().trialOffset != 0) {
    json["trialOffset"] = result.config().trialOffset;
  }
  json["trials"] = run.codelengths.size();
  json["numTrials"] = result.config().numTrials;
  // The same identity the text header carries (#1026); absent when unknown.
  if (!run.identities.configFingerprint.empty())
    json["configFingerprint"] = run.identities.configFingerprint;
  if (run.identities.input.known())
    json["input"] = Json::parse(inputIdentityJson(run.identities.input));
  if (run.identities.clusterData.known())
    json["clusterData"] = Json::parse(inputIdentityJson(run.identities.clusterData));
  if (run.identities.metaData.known())
    json["metaData"] = Json::parse(inputIdentityJson(run.identities.metaData));
  json["numLevels"] = result.partition.maxTreeDepth();
  json["numTopModules"] = result.partition.numTopModules();

  Json numModules = Json::array();
  for (const auto& level : perLevelCodelength(result.root())) {
    numModules.push_back(level.numModules);
  }
  json["numModules"] = std::move(numModules);
  json["relativeCodelengthSavings"] = result.partition.relativeCodelengthSavings();
  // Like the .ftree *Links header: undirdir is clustered, and its module links written, as directed.
  json["directed"] = !result.config().isUndirectedClustering();
  json["flowModel"] = flowModelToString(result.config().flowModel);
  json["higherOrder"] = result.config().haveMemory();

  if (result.config().haveMemory()) {
    json["stateLevel"] = states;
  }

  if (result.config().isBipartite()) {
    json["bipartiteStartId"] = result.network.bipartiteStartId();
  }

  writeJsonObjectPrefix(outStream, json);
  outStream << ",\"nodes\":[";

  const auto& metaData = result.network.metaData();
  auto metadataJson = [&metaData](auto nodeId) {
    Json metadata;
    const auto metaIt = metaData.find(nodeId);
    if (metaIt == metaData.end()) {
      return metadata;
    }
    const auto& meta = metaIt->second;
    for (unsigned int i = 0; i < meta.size(); ++i) {
      metadata[std::to_string(i)] = std::to_string(meta[i]);
    }
    return metadata;
  };
  JsonRowWriter node(outStream);

  if (view.isHigherOrderPhysicalLevel()) {
    view.forEachLeaf(1, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
      node.beginRow();
      node.field("path", row.path);
      node.field("name", row.name);
      node.field("flow", jsonOutputNumber(row.flow));
      node.field("mec", jsonOutputNumber(row.modularCentrality));
      node.field("id", row.physicalId);
      node.endRow();
    });
  } else {
    const unsigned int numModuleLevels = result.partition.haveModules() ? result.partition.maxTreeDepth() - 1 : 0;
    const auto modulesOfLeaves = view.multilevelModules(numModuleLevels, OutputLeafPolicy::HideBipartite);
    auto leafModules = modulesOfLeaves.cbegin();
    std::vector<unsigned int> modules { 1 };

    view.forEachLeaf(1, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
      node.beginRow();
      node.field("path", row.path);
      if (numModuleLevels > 0) {
        modules.assign(leafModules, leafModules + numModuleLevels);
        leafModules += numModuleLevels;
      }
      node.field("modules", modules);
      node.field("name", row.name);
      node.field("flow", jsonOutputNumber(row.flow));
      node.field("mec", jsonOutputNumber(row.modularCentrality));

      // can't currently use both memory and meta map equation
      if (view.hasMetaData() && !states) {
        const auto metadata = metadataJson(row.physicalId);
        if (!metadata.empty()) {
          node.field("metadata", metadata);
        }
      }

      if (states) {
        node.field("stateId", row.stateId);
        if (view.isMultilayer()) {
          node.field("layerId", row.layerId);
        }
      }

      node.field("id", row.physicalId);
      node.endRow();
    });
  }
  outStream << "],\"modules\":[";

  auto firstModule = true;
  view.forEachModule([&](const OutputModuleRow& module) {
    Json item;
    item["path"] = modulePathJson(module.jsonPath);
    item["enterFlow"] = jsonOutputNumber(module.enterFlow);
    item["exitFlow"] = jsonOutputNumber(module.exitFlow);
    item["numEdges"] = module.links.size();
    item["numChildren"] = module.numChildren;
    item["codelength"] = jsonOutputNumber(module.codelength);

    if (!firstModule) {
      outStream << ",";
    }
    firstModule = false;

    if (writeLinks) {
      writeJsonObjectPrefix(outStream, item);
      outStream << ",\"links\":[";
      JsonRowWriter link(outStream);
      for (const auto& moduleLink : module.links) {
        link.beginRow();
        link.field("source", moduleLink.first.first);
        link.field("target", moduleLink.first.second);
        link.field("flow", jsonOutputNumber(moduleLink.second));
        link.endRow();
      }
      outStream << "]}";
    } else {
      outStream << item;
    }
  });
  outStream << "]}";
}

static void writeCsvTree(const PartitionResult& result, std::ostream& outStream, bool states)
{
  auto oldPrecision = outStream.precision();
  OutputView view(result, states);
  outStream << std::setprecision(6);

  outStream << "path,flow,name,";

  if (view.isHigherOrderPhysicalLevel()) {
    outStream << view.nodeIdHeaderName() << "\n";
  } else {
    if (states) {
      outStream << view.nodeIdHeaderName() << ",";
      if (view.isMultilayer())
        outStream << "layer_id,";
    }
    outStream << "node_id\n";
  }

  RowBuffer rows(outStream);
  view.forEachLeaf(1, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
    // RFC 4180: a quote inside a quoted field is written twice. Without it a name
    // containing one closed the field early and the row came out with more columns than
    // the header, so every CSV reader mis-parsed it (#908).
    rows << row.path << ',' << row.flow << ',' << io::csvQuoted(row.name) << ',';

    if (states) {
      rows << row.stateId << ',';
      if (view.isMultilayer())
        rows << row.layerId << ',';
    }

    rows << row.physicalId << '\n';
  });

  rows.flush();
  outStream.precision(oldPrecision);
}

std::string writeTree(const PartitionResult& result, const std::string& filename, bool states)
{
  auto outputFilename = getOutputFilename(result, filename, ".tree", states);
  SafeOutFile outFile { outputFilename, std::ios_base::out, result.config().overwriteOutput() };
  // The .tree honours --hide-bipartite-nodes; only the flow tree below needs the
  // feature nodes kept, and deciding it here rather than from the global printFlowTree
  // flag is what stops --ftree from un-hiding them in this file too (#908).
  writeTree(result, outFile, states, OutputLeafPolicy::HideBipartite);
  outFile.commit();
  return outputFilename;
}

std::string writeFlowTree(const PartitionResult& result, const std::string& filename, bool states)
{
  auto outputFilename = getOutputFilename(result, filename, ".ftree", states);
  SafeOutFile outFile { outputFilename, std::ios_base::out, result.config().overwriteOutput() };
  // The link section refers to the feature nodes, so they stay in this file.
  writeTree(result, outFile, states, OutputLeafPolicy::KeepBipartite);
  writeTreeLinks(result, outFile, states);
  outFile.commit();
  return outputFilename;
}

std::string writeNewickTree(const PartitionResult& result, const std::string& filename, bool states)
{
  auto outputFilename = getOutputFilename(result, filename, ".nwk", states);
  SafeOutFile outFile { outputFilename, std::ios_base::out, result.config().overwriteOutput() };
  writeNewickTree(result, outFile, states);
  outFile.commit();
  return outputFilename;
}

std::string writeJsonTree(const PartitionResult& result, const std::string& filename, bool states, bool writeLinks)
{
  auto outputFilename = getOutputFilename(result, filename, ".json", states);
  SafeOutFile outFile { outputFilename, std::ios_base::out, result.config().overwriteOutput() };
  writeJsonTree(result, outFile, states, writeLinks);
  outFile.commit();
  return outputFilename;
}

std::string writeCsvTree(const PartitionResult& result, const std::string& filename, bool states)
{
  auto outputFilename = getOutputFilename(result, filename, ".csv", states);
  SafeOutFile outFile { outputFilename, std::ios_base::out, result.config().overwriteOutput() };
  writeCsvTree(result, outFile, states);
  outFile.commit();
  return outputFilename;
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
  json["config"] = Json::parse(canonicalConfigJson(config));
  // The run's captured fingerprint when a run has happened, else computed from
  // the live config so a not-yet-run instance still reports what it would run.
  json["configFingerprint"] = run.identities.configFingerprint.empty() ? configFingerprint(config) : run.identities.configFingerprint;
  json["input"] = Json::parse(inputIdentityJson(run.identities.input));
  json["clusterData"] = Json::parse(inputIdentityJson(run.identities.clusterData));
  json["metaData"] = Json::parse(inputIdentityJson(run.identities.metaData));
  return json.dump();
}

} // namespace infomap
