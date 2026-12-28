/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include <nlohmann/json.hpp>

#include "OutputFormats.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace infomap {

namespace {

  const std::string textMimeType = "text/plain;charset=utf-8";
  const std::string jsonMimeType = "application/json;charset=utf-8";
  using Json = nlohmann::ordered_json;

  std::vector<OutputFileFormat> orderedOutputFiles()
  {
    std::vector<OutputFileFormat> files;
    for (const auto& format : outputFormats())
      files.insert(files.end(), format.files.begin(), format.files.end());
    std::sort(files.begin(), files.end(), [](const OutputFileFormat& a, const OutputFileFormat& b) {
      return a.resultOrder < b.resultOrder;
    });
    return files;
  }

} // namespace

const std::vector<OutputFormat>& outputFormats()
{
  static const std::vector<OutputFormat> formats = {
    { "clu", OutputKind::Clu, "node modules", &Config::printClu, {
                                                                     { "clu", "Clu", false, "", "clu", textMimeType, 0 },
                                                                     { "clu_states", "Clu", true, "_states", "clu", textMimeType, 5 },
                                                                 } },
    { "tree", OutputKind::Tree, "tree", &Config::printTree, {
                                                                { "tree", "Tree", false, "", "tree", textMimeType, 1 },
                                                                { "tree_states", "Tree", true, "_states", "tree", textMimeType, 6 },
                                                            } },
    { "ftree", OutputKind::FlowTree, "flow tree", &Config::printFlowTree, {
                                                                              { "ftree", "Ftree", false, "", "ftree", textMimeType, 2 },
                                                                              { "ftree_states", "Ftree", true, "_states", "ftree", textMimeType, 7 },
                                                                          } },
    { "newick", OutputKind::Newick, "Newick tree", &Config::printNewick, {
                                                                             { "newick", "Newick", false, "", "nwk", textMimeType, 11 },
                                                                             { "newick_states", "Newick", true, "_states", "nwk", textMimeType, 12 },
                                                                         } },
    { "json", OutputKind::Json, "JSON tree", &Config::printJson, {
                                                                     { "json", "JSON", false, "", "json", jsonMimeType, 13 },
                                                                     { "json_states", "JSON", true, "_states", "json", jsonMimeType, 14 },
                                                                 } },
    { "csv", OutputKind::Csv, "CSV tree", &Config::printCsv, {
                                                                 { "csv", "CSV", false, "", "csv", textMimeType, 15 },
                                                                 { "csv_states", "CSV", true, "_states", "csv", textMimeType, 16 },
                                                             } },
    { "network", OutputKind::PajekNetwork, "Pajek network", &Config::printPajekNetwork, {
                                                                                            { "net", "Network", false, "", "net", textMimeType, 3 },
                                                                                            { "states_as_physical", "States as physical", false, "_states_as_physical", "net", textMimeType, 4 },
                                                                                        } },
    { "states", OutputKind::StateNetwork, "state network", &Config::printStateNetwork, {
                                                                                           { "states", "States", true, "_states", "net", textMimeType, 8 },
                                                                                       } },
    { "flow", OutputKind::FlowNetwork, "flow network", &Config::printFlowNetwork, {
                                                                                      { "flow", "Flow", false, "_flow", "net", textMimeType, 9 },
                                                                                      { "flow_as_physical", "Flow states as physical", true, "_states_as_physical_flow", "net", textMimeType, 10 },
                                                                                  } },
  };
  return formats;
}

std::vector<std::string> outputFormatNames()
{
  const auto& formats = outputFormats();
  std::vector<std::string> names;
  names.reserve(formats.size());
  std::transform(formats.begin(), formats.end(), std::back_inserter(names), [](const auto& format) { return format.optionName; });
  return names;
}

const OutputFormat& outputFormat(OutputKind kind)
{
  const auto& formats = outputFormats();
  const auto format = std::find_if(formats.begin(), formats.end(), [kind](const auto& candidate) { return candidate.kind == kind; });
  if (format == formats.end())
    throw std::logic_error("Output kind without a format");
  return *format;
}

const OutputFormat* findOutputFormat(const std::string& optionName)
{
  const auto& formats = outputFormats();
  const auto format = std::find_if(formats.begin(), formats.end(), [&optionName](const OutputFormat& f) { return f.optionName == optionName; });
  return format != formats.end() ? &*format : nullptr;
}

std::string outputFilename(const std::string& basename, const OutputFileFormat& file)
{
  return basename + file.suffix + "." + file.extension;
}

std::string outputFormatsManifestJson()
{
  Json json;
  Json resultOrder = Json::array();
  for (const auto& file : orderedOutputFiles()) {
    resultOrder.push_back(file.resultKey);
  }
  json["resultOrder"] = std::move(resultOrder);

  Json formats = Json::array();
  for (const auto& format : outputFormats()) {
    Json formatJson;
    formatJson["optionName"] = format.optionName;
    Json files = Json::array();
    for (const auto& file : format.files) {
      Json fileJson;
      fileJson["key"] = file.resultKey;
      fileJson["name"] = file.displayName;
      fileJson["isStates"] = file.states;
      fileJson["suffix"] = file.suffix;
      fileJson["extension"] = file.extension;
      fileJson["mimeType"] = file.mimeType;
      files.push_back(std::move(fileJson));
    }
    formatJson["files"] = std::move(files);
    formats.push_back(std::move(formatJson));
  }
  json["formats"] = std::move(formats);
  return json.dump(2) + '\n';
}

} // namespace infomap
