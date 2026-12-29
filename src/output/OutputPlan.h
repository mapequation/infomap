/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OUTPUT_PLAN_H_
#define OUTPUT_PLAN_H_

#include "../config/OutputFormats.h"

#include <cstdint>
#include <string>
#include <vector>

namespace infomap {

struct Config;

// Which files a run writes, from its settings. Nothing is written here: see OutputArtifacts.h.

enum class OutputPhase : std::uint8_t {
  BeforeFlow,
  AfterFlow,
  AfterPartition
};

// A file with the network or the partition
struct OutputArtifact {
  std::string resultKey; // Of the file format, see OutputFormats.h
  std::string label; // For the log
  std::string filename;
  OutputKind kind = OutputKind::Tree;
  bool states = false;
};

// A JSON report about the run
struct ReportArtifact {
  std::string resultKey;
  std::string path;
  std::string option; // That gives the path
};

// The files that have names of their own for each trial have its number, from 1, in them, and those
// of the best trial, 0, do not
std::string outputBasename(const Config& config, unsigned int trial = 0);

std::vector<OutputArtifact> planOutputArtifacts(const Config& config, OutputPhase phase, unsigned int trial = 0);

// If each trial has files of its own
bool writesAllTrials(const Config& config);

// Not those that go to the standard output
std::vector<ReportArtifact> planReportArtifacts(const Config& config);

} // namespace infomap

#endif // OUTPUT_PLAN_H_
