/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunSummary.h"
#include "RunResult.h"
#include "../core/InfoNode.h"
#include "../output/PartitionResult.h"
#include "../network/StateNetwork.h"
#include "../utils/Console.h"
#include "../utils/Date.h"
#include "../utils/Log.h"
#include "../utils/Stopwatch.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../utils/formatters.h"
#include "../utils/infomath.h"
#include "../version.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>

namespace infomap {

namespace {

  void printSetting(const char* label, const std::string& value)
  {
    Log::print(0, "{} {:<10} {}\n", Console::bullet(), label, value);
  }

  // The first trial with the shortest codelength is the best, and the others with it are ties
  void printTrialTable(const std::vector<TrialResult>& trials)
  {
    const Console::Style style = Console::style();
    const auto best = std::min_element(trials.begin(), trials.end(), [](const TrialResult& a, const TrialResult& b) { return a.codelength < b.codelength; });
    bool markedBest = false;
    Log::print(0, "  {}Trial  Codelength     Top modules  Best{}\n", style.dim, style.reset);
    for (unsigned int i = 0; i < trials.size(); ++i) {
      const bool isMin = std::abs(trials[i].codelength - best->codelength) < codelengthTolerance;
      const bool isBest = isMin && !markedBest;
      const bool isTie = isMin && markedBest;
      if (isBest)
        markedBest = true;
      Log::print(0, "  {:>5}  {:>12}  {:>11}  {}{}{}\n", i + 1, text::toPrecision(trials[i].codelength), trials[i].numTopModules, isBest ? style.green : isTie ? style.yellow
                                                                                                                                                               : "",
                 isBest ? "best" : isTie ? "tie"
                                         : "",
                 style.reset);
    }
  }

  // Flow-weighted effective number of top modules: the perplexity 2^H of the
  // top modules' flow distribution, as in the Python effective_num_top_modules.
  double effectiveNumTopModules(const InfoNode& root)
  {
    const double entropy = std::accumulate(root.begin(), root.end(), 0.0, [](double sum, const InfoNode& module) { return sum - infomath::plogp(module.data.flow); });
    return std::exp2(entropy);
  }

  struct Range {
    double min;
    double average;
    double max;
  };

  Range rangeOf(const std::vector<double>& values)
  {
    const auto minMax = std::minmax_element(values.begin(), values.end());
    const double sum = std::accumulate(values.begin(), values.end(), 0.0);
    return { *minMax.first, sum / static_cast<double>(values.size()), *minMax.second };
  }

  void printRanges(const std::vector<TrialResult>& trials)
  {
    std::vector<double> codelengths;
    std::vector<double> numTopModules;
    for (const auto& trial : trials) {
      codelengths.push_back(trial.codelength);
      numTopModules.push_back(trial.numTopModules);
    }
    const auto codelength = rangeOf(codelengths);
    const auto topModules = rangeOf(numTopModules);
    Console::metric("Codelength min/avg/max", "{} / {} / {}", text::toPrecision(codelength.min), text::toPrecision(codelength.average), text::toPrecision(codelength.max));
    Console::metric("Top modules min/avg/max", "{:.0f} / {} / {:.0f}", topModules.min, text::toFixed(topModules.average, 1), topModules.max);
  }

  void printSolution(const RunResult& result, const PartitionResult& partitionResult)
  {
    const auto& partition = partitionResult.partition;
    Console::metric("Nodes", "{}", partition.numLeafNodes());
    Console::metric("Links", "{}", partitionResult.network.numLinks());
    Console::metric("Average degree", text::toFixed(partitionResult.network.numLinks() * 2.0 / partition.numLeafNodes(), 1));
    Console::metric("Top modules", "{} ({} non-trivial, {} effective)", partition.numTopModules(), partition.countNonTrivialTopModules(), text::toFixed(effectiveNumTopModules(partition.root()), 1));
    Console::metric("Levels", "{}", result.bestNumLevels);
    Console::metric("One-level codelength", text::toPrecision(partition.referenceOneLevelCodelength()));
    Console::metric("Best codelength", text::toPrecision(result.bestCodelength));
  }

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  void printLossyTerms(const RunResult& result, const PartitionResult& partitionResult)
  {
    const auto& partition = partitionResult.partition;
    Console::metric("Objective J", text::toPrecision(result.bestCodelength));
    Console::metric("Lossy rate", text::toPrecision(partition.objective().getLossyRate()));
    Console::metric("Lossy distortion", text::toPrecision(partition.objective().getLossyDistortion()));
    Console::metric("Lambda", text::toPrecision(partitionResult.config().lossyLambda));
    const auto noise = partition.noiseTopModules();
    std::string noiseSummary = std::to_string(noise.size()) + " of " + std::to_string(partition.numTopModules());
    if (!noise.empty()) {
      noiseSummary += " (index:";
      for (auto i : noise)
        noiseSummary += " " + std::to_string(i);
      noiseSummary += ')';
    }
    Console::metric("Noise modules", noiseSummary);
  }
#endif

} // namespace

void printRunStart(const Config& config, const Date& startDate, unsigned int numInitialModuleIds)
{
  const Console::Style style = Console::style();
  Log::print(0, "{}Infomap v{}{}\n", style.bold, INFOMAP_VERSION, style.reset);
  Log::print(0, "{}{} started {}{}\n", style.dim, Console::branch(), startDate, style.reset);
  printSetting("Input", config.networkFile);
  printSetting("Output", config.noFileOutput ? "disabled" : config.outDirectory);
  if (!config.parsedOptions.empty())
    printSetting("Options", text::stringify(config.parsedOptions, ", "));
  if (numInitialModuleIds > 0)
    printSetting("Initial", fmt::format(FMT_STRING("{} module ids"), numInitialModuleIds));
  Log::write(0, "\n");
#ifdef _OPENMP
  // The number of threads is told when it is settled. To ask OpenMP for it here would start them.
  printSetting("Runtime", fmt::format(FMT_STRING("OpenMP {}"), _OPENMP));
#endif
}

void printRunEnd(const Date& endDate, const Stopwatch& elapsedTime)
{
  const Console::Style style = Console::style();
  Log::print(0, "\n{}Finished {} in {}{}\n", style.dim, endDate, elapsedTime, style.reset);
}

void printRunSummary(const RunResult& result, const PartitionResult& partitionResult)
{
  Console::section(fmt::format(FMT_STRING("Summary after {}{}"), result.numTrials(), result.numTrials() > 1 ? " trials" : " trial"));
  if (result.stoppedEarly) {
    const unsigned int patience = Config::convergePatience;
    Console::detail(0, "auto: stopped after {} trials (no improvement in last {})", result.numTrials(), patience);
  }
  if (result.numTrials() > 1) {
    printTrialTable(result.trials);
    printRanges(result.trials);
  }
  printSolution(result, partitionResult);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (partitionResult.config().lossy)
    printLossyTerms(result, partitionResult);
#endif
  Console::metric("Relative savings", "{}%", text::toFixed(partitionResult.partition.relativeCodelengthSavings() * 100, 2));
  Log::write(0, "\n");
  Log::print(0, "{}\n", result.bestStatistics);
}

} // namespace infomap
