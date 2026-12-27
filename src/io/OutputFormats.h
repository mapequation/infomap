/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OUTPUT_FORMATS_H_
#define OUTPUT_FORMATS_H_

#include "Config.h"

#include <cstdint>
#include <string>
#include <vector>

namespace infomap {

enum class OutputKind : std::uint8_t {
  Clu,
  Tree,
  FlowTree,
  Newick,
  Json,
  Csv,
  PajekNetwork,
  StateNetwork,
  FlowNetwork
};

// One of the files that a format can write
struct OutputFileFormat {
  std::string resultKey;
  std::string displayName;
  bool states;
  std::string suffix;
  std::string extension;
  std::string mimeType;
  unsigned int resultOrder;
};

// Everything there is to know about an output format but how to write it
struct OutputFormat {
  std::string optionName; // Of the value to --output
  OutputKind kind;
  std::string label; // For the log
  bool Config::* setting; // That asks for it
  std::vector<OutputFileFormat> files;

  // For a format of the partition: the file with the state nodes, or the one with the physical nodes
  const OutputFileFormat& partitionFile(bool states) const { return files.at(states ? 1 : 0); }
};

const std::vector<OutputFormat>& outputFormats();
std::vector<std::string> outputFormatNames();
const OutputFormat& outputFormat(OutputKind kind);
// Null if there is no such format
const OutputFormat* findOutputFormat(const std::string& optionName);
std::string outputFilename(const std::string& basename, const OutputFileFormat& file);
std::string outputFormatsManifestJson();

} // namespace infomap

#endif // OUTPUT_FORMATS_H_
