/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputPreflight.h"
#include "Config.h"
#include "InfomapError.h"
#include "OutputPlan.h"
#include "SafeFile.h"
#include "../utils/format.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace infomap {

namespace {

  std::string foldSeparators(const std::string& path)
  {
    std::string folded;
    folded.reserve(path.size());
    for (char c : path) {
      const char separator = c == '\\' ? '/' : c;
#ifdef _WIN32
      // Keep a leading "//". On Windows that prefix is the whole difference
      // between a UNC path ("\\server\share\x") and a root-relative one
      // ("\server\share\x"), which name different files; folding them together
      // would refuse a run that overwrites nothing. POSIX has no such
      // distinction -- Linux and macOS resolve "//x" to "/x" -- so there the
      // collapse stays unconditional.
      const bool atUncPrefix = folded.size() == 1 && folded[0] == '/';
#else
      const bool atUncPrefix = false;
#endif
      if (separator == '/' && !folded.empty() && folded.back() == '/' && !atUncPrefix)
        continue;
      folded.push_back(separator);
    }
    return folded;
  }

  bool isAbsolutePath(const std::string& folded)
  {
    if (folded.empty())
      return false;
    if (folded[0] == '/') // POSIX, and a Windows root-relative path
      return true;
#ifdef _WIN32
    // "C:/...". Only on Windows: on POSIX "a:/b" is a relative path into a
    // directory named "a:", and calling it absolute would skip the anchoring.
    const char drive = folded[0];
    const bool isDriveLetter = (drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z');
    return folded.size() >= 3 && isDriveLetter && folded[1] == ':' && folded[2] == '/';
#else
    return false;
#endif
  }

  // Relative paths on both sides of the comparison resolve against the working
  // directory, and the preflight runs before anything can chdir, so reading it
  // once is enough.
  const std::string& workingDirectory()
  {
    static const std::string cwd = currentWorkingDirectory();
    return cwd;
  }

  // Path comparison for "would this output overwrite an input?". std::filesystem
  // is C++17 and this translation unit is C++14; realpath/stat are POSIX-only and
  // the project also builds on Windows. So: fold separators, collapse repeated
  // ones, resolve a relative path against the working directory, and drop "./"
  // segments, then compare. Anchoring to the working directory is what lets the
  // two sides be given in different forms -- a bare `ml.net` input against an
  // absolute output directory names the same file, and so does every combination
  // of that (absolute input with `.`, absolute --summary-json path).
  // It does not resolve symlinks, "..", Windows case-insensitivity, or the
  // extended-length "\\?\C:\" prefix, so it can miss an exotic aliasing; it never
  // reports a collision that is not one --
  // note that anchoring only ever makes two paths that already named the same
  // file compare equal, since the anchor is the same string for both sides. If
  // the working directory cannot be read at all, the comparison degrades to the
  // paths as given, which is a miss and never a false refusal.
  std::string normalizePathForComparison(const std::string& path)
  {
    std::string folded = foldSeparators(path);
    if (!folded.empty() && !isAbsolutePath(folded)) {
      const std::string& cwd = workingDirectory();
      if (!cwd.empty())
        folded = foldSeparators(cwd + "/" + folded);
    }

    std::string result;
    result.reserve(folded.size());
    for (std::size_t i = 0; i < folded.size();) {
      const bool atSegmentStart = i == 0 || folded[i - 1] == '/';
      if (atSegmentStart && folded.compare(i, 2, "./") == 0) {
        i += 2;
        continue;
      }
      result.push_back(folded[i]);
      ++i;
    }
    return result;
  }

  // Every file the run reads. Writing a result over any of them destroys input.
  std::vector<std::string> inputPaths(const Config& config)
  {
    std::vector<std::string> inputs;
    inputs.push_back(config.networkFile);
    inputs.push_back(config.clusterDataFile);
    inputs.push_back(config.metaDataFile);
    inputs.insert(inputs.end(), config.additionalInput.begin(), config.additionalInput.end());
    return inputs;
  }

  struct PlannedFile {
    std::string path;
    std::string option; // That gives the path. Empty if it is named by the output directory and name.
  };

  // Every file that a run from the command line writes, in all phases and for all trials
  std::vector<PlannedFile> plannedFiles(Config config, HigherOrderInput higherOrder)
  {
    // The settings get this from the network before the first file is written. A caller can have
    // set it too, and it is never taken back.
    if (higherOrder == HigherOrderInput::Yes)
      config.setStateOutput();

    std::vector<PlannedFile> files;
    const auto add = [&](OutputPhase phase, unsigned int trial) {
      for (const auto& artifact : planOutputArtifacts(config, phase, trial))
        files.push_back({ artifact.filename, "" });
    };
    add(OutputPhase::BeforeFlow, 0);
    add(OutputPhase::AfterFlow, 0);
    add(OutputPhase::AfterPartition, 0);
    if (config.printAllTrials && config.numTrials > 1) {
      for (unsigned int i = 0; i < config.numTrials; ++i)
        add(OutputPhase::AfterPartition, config.trialOffset + i + 1);
    }
    for (const auto& report : planReportArtifacts(config))
      files.push_back({ report.path, report.option });
    return files;
  }

  // Whatever --no-overwrite says, as the input would be lost. A plain command can do it, when it
  // writes to the directory of the input in the format of the input, as with
  // `Infomap net.json . -o json`.
  void refuseToOverwriteInput(const std::vector<PlannedFile>& files, const Config& config)
  {
    const auto inputs = inputPaths(config);
    for (const auto& file : files) {
      const auto output = normalizePathForComparison(file.path);
      const auto input = std::find_if(inputs.begin(), inputs.end(), [&output](const std::string& path) {
        return !path.empty() && normalizePathForComparison(path) == output;
      });
      if (input == inputs.end())
        continue;
      const auto guidance = file.option.empty()
          ? std::string("Write to a different directory, or pass --out-name to give the result a different basename.")
          : fmt::format(FMT_STRING("Point {} at a different file."), file.option);
      throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Refusing to write output '{}' over the input file '{}'. {}"), file.path, *input, guidance));
    }
  }

  void refuseToOverwriteOutput(const std::vector<PlannedFile>& files)
  {
    for (const auto& file : files) {
      if (pathExists(file.path))
        throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Output file already exists: '{}'"), file.path));
    }
  }

} // namespace

void preflightOutputTargets(const Config& config, HigherOrderInput higherOrder)
{
  const auto files = plannedFiles(config, higherOrder);
  refuseToOverwriteInput(files, config);
  if (!config.overwriteOutput())
    refuseToOverwriteOutput(files);
}

} // namespace infomap
