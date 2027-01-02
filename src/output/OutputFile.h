/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OUTPUT_FILE_H_
#define OUTPUT_FILE_H_

#include "../config/OutputFormats.h"
#include "PartitionResult.h"
#include "../utils/SafeFile.h"

#include <ios>
#include <string>

namespace infomap {

struct Config;

// `filename`, or if it is empty the default one from the output directory and the name of the run
std::string outputFilename(const Config& config, const std::string& filename, OutputKind kind, bool states);

// The comments at the top of the text files: which run, network and settings made the file, and
// how good the partition is
std::string outputFileHeader(const PartitionResult& result, bool states);

// Let `write` fill in the file, which gets its name only when it is complete. Returns the name.
template <typename Write>
std::string writeOutputFile(const PartitionResult& result, const std::string& filename, OutputKind kind, bool states, Write write)
{
  const auto name = outputFilename(result.config(), filename, kind, states);
  SafeOutFile file { name, std::ios_base::out, result.overwritesFiles() };
  write(file);
  file.commit();
  return name;
}

} // namespace infomap

#endif // OUTPUT_FILE_H_
