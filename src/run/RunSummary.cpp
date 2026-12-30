/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunSummary.h"
#include "RunResult.h"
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

  // The first trial with the shortest codelength is the best, and the others with it are ties
  void printTrialTable(const std::vector<TrialResult>& trials)
  {
    Console console;
    const auto best = std::min_element(trials.begin(), trials.end(), [](const TrialResult& a, const TrialResult& b) { return a.codelength < b.codelength; });
    bool markedBest = false;
    Log().print("  {}Trial  Codelength     Top modules  Best{}\n", console.dim(), console.reset());
    for (unsigned int i = 0; i < trials.size(); ++i) {
      const bool isMin = std::abs(trials[i].codelength - best->codelength) < codelengthTolerance;
      const bool isBest = isMin && !markedBest;
      const bool isTie = isMin && markedBest;
      if (isBest)
        markedBest = true;
      Log().print("  {:>5}  {:>12}  {:>11}  {}{}{}\n",
                  i + 1,
                  text::toPrecision(trials[i].codelength),
                  trials[i].numTopModules,
                  isBest ? console.green() : isTie ? console.yellow()
                                                   : "",
                  isBest ? "best" : isTie ? "tie"
                                          : "",
                  console.reset());
    }
  }

  // Flow-weighted effective number of top modules: the perplexity 2^H of the
  // top modules' flow distribution, as in the Python effective_num_top_modules.
  double effectiveNumTopModules(const ModuleNode& root)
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

  void printRanges(const Console& console, const std::vector<TrialResult>& trials)
  {
    std::vector<double> codelengths;
    std::vector<double> numTopModules;
    for (const auto& trial : trials) {
      codelengths.push_back(trial.codelength);
      numTopModules.push_back(trial.numTopModules);
    }
    const auto codelength = rangeOf(codelengths);
    const auto topModules = rangeOf(numTopModules);
    console.metric("Codelength min/avg/max", fmt::format(FMT_STRING("{} / {} / {}"), text::toPrecision(codelength.min), text::toPrecision(codelength.average), text::toPrecision(codelength.max)));
    console.metric("Top modules min/avg/max", fmt::format(FMT_STRING("{:.0f} / {} / {:.0f}"), topModules.min, text::toPrecision(topModules.average, 1, true), topModules.max));
  }

  void printSolution(const Console& console, const RunResult& result, const PartitionResult& partitionResult)
  {
    const auto& partition = partitionResult.partition;
    console.metric("Nodes", fmt::to_string(partition.numLeafNodes()));
    console.metric("Links", fmt::to_string(partitionResult.network.numLinks()));
    console.metric("Average degree", text::toPrecision(partitionResult.network.numLinks() * 2.0 / partition.numLeafNodes(), 1, true));
    console.metric("Top modules", fmt::format(FMT_STRING("{} ({} non-trivial, {} effective)"), partition.numTopModules(), partition.countNonTrivialTopModules(), text::toPrecision(effectiveNumTopModules(partition.root()), 1, true)));
    console.metric("Levels", fmt::to_string(result.bestNumLevels));
    console.metric("One-level codelength", text::toPrecision(partition.referenceOneLevelCodelength()));
    console.metric("Best codelength", text::toPrecision(result.bestCodelength));
  }

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  void printLossyTerms(const Console& console, const RunResult& result, const PartitionResult& partitionResult)
  {
    const auto& partition = partitionResult.partition;
    console.metric("Objective J", text::toPrecision(result.bestCodelength));
    console.metric("Lossy rate", text::toPrecision(partition.objective().getLossyRate()));
    console.metric("Lossy distortion", text::toPrecision(partition.objective().getLossyDistortion()));
    console.metric("Lambda", text::toPrecision(partitionResult.config().lossyLambda));
    const auto noise = partition.noiseTopModules();
    std::string noiseSummary = std::to_string(noise.size()) + " of " + std::to_string(partition.numTopModules());
    if (!noise.empty()) {
      noiseSummary += " (index:";
      for (auto i : noise)
        noiseSummary += " " + std::to_string(i);
      noiseSummary += ')';
    }
    console.metric("Noise modules", noiseSummary);
  }
#endif

} // namespace

void printRunStart(const Config& config, const Date& startDate, unsigned int numInitialModuleIds)
{
  Console console;
  Log().print("{}Infomap v{}{}\n", console.bold(), INFOMAP_VERSION, console.reset());
  Log().print("{}{} started {}{}\n", console.dim(), console.branch(), startDate, console.reset());
  Log().print("{} Input      {}\n", console.bullet(), config.networkFile);
  Log().print("{} Output     {}\n", console.bullet(), config.noFileOutput ? "disabled" : config.outDirectory);
  if (!config.parsedOptions.empty()) {
    Log().print("{} Options    ", console.bullet());
    for (unsigned int i = 0; i < config.parsedOptions.size(); ++i) {
      if (i > 0)
        Log() << ", ";
      Log() << config.parsedOptions[i];
    }
    Log() << "\n";
  }
  if (numInitialModuleIds > 0) {
    Log().print("{} Initial    {} module ids\n", console.bullet(), numInitialModuleIds);
  }
  Log() << "\n";
#ifdef _OPENMP
  // The number of threads is told when it is settled. To ask OpenMP for it here would start them.
  Log().print("{} Runtime    OpenMP {}\n", console.bullet(), _OPENMP);
#endif
}

void printRunEnd(const Date& endDate, const Stopwatch& elapsedTime)
{
  Console console;
  Log().print("\n{}Finished {} in {}{}\n", console.dim(), endDate, elapsedTime, console.reset());
}

void printRunSummary(const RunResult& result, const PartitionResult& partitionResult)
{
  const Console console;
  console.section(fmt::format(FMT_STRING("Summary after {}{}"), result.numTrials(), result.numTrials() > 1 ? " trials" : " trial"));
  if (result.stoppedEarly) {
    const unsigned int patience = Config::convergePatience;
    Console::detail(0, "auto: stopped after {} trials (no improvement in last {})", result.numTrials(), patience);
  }
  if (result.numTrials() > 1) {
    printTrialTable(result.trials);
    printRanges(console, result.trials);
  }
  printSolution(console, result, partitionResult);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (partitionResult.config().lossy)
    printLossyTerms(console, result, partitionResult);
#endif
  console.metric("Relative savings", fmt::format(FMT_STRING("{}%"), text::toPrecision(partitionResult.partition.relativeCodelengthSavings() * 100, 2, true)));
  Log() << "\n";
  Log().print("{}\n", result.bestStatistics);
}

} // namespace infomap
