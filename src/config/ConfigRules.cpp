/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ConfigRules.h"
#include "Config.h"
#include "OutputFormats.h"
#include "../utils/FileSystem.h"
#include "../utils/FileURI.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>

namespace infomap {

namespace {

  void applyOutputFormats(Config& config)
  {
    for (const auto& name : text::split(config.outputFormats, ',')) {
      const auto* format = findOutputFormat(name);
      if (format == nullptr)
        throw std::runtime_error(fmt::format(FMT_STRING("Unrecognized output format: '{}'."), name));
      config.*format->setting = true;
    }
  }

  void applyLibraryOutputDefaults(Config& config)
  {
    if (!config.isCLI && config.outDirectory.empty())
      config.noFileOutput = true;
  }

  void validateRequiredCliOutput(const Config& config)
  {
    if (!config.noFileOutput && config.outDirectory.empty() && config.isCLI) {
      throw std::runtime_error("Missing out_directory");
    }
  }

  void applyOptionInteractions(Config& config)
  {
    if (config.regularized) {
      config.recordedTeleportation = true;
    }

    // The flag only reshapes the prior network that --regularized builds. Without it
    // there is no prior to restrict, and every other multilayer model already treats a
    // node as absent from the layers whose links never mention it.
    if (config.multilayerSkipAbsentNodes && !config.regularized) {
      throw std::runtime_error("--multilayer-skip-absent-nodes requires --regularized");
    }

    if (config.noInfomap) {
      config.numTrials = 1;
    }

    // --converge reinterprets numTrials as a cap, and falls back to the default cap
    // when the caller did not give one. Both signals are needed to decide that:
    //   * the value, because a library caller mutates the struct and calls
    //     adaptDefaults(), leaving parsedOptions empty -- provenance alone would
    //     read a deliberate numTrials = 4 as "not given" and overwrite it;
    //   * the provenance, because numTrials == 1 is also what an explicit
    //     `-N 1 --converge` gives. A cap of one makes --converge a no-op, but that
    //     is the caller's call to make.
    //
    // Two paths cannot tell the difference, and get the default cap:
    //   * a library caller who sets numTrials = 1 deliberately, since
    //     nothing distinguishes that from leaving it untouched;
    //   * the Python/R bindings do parse an argument string, but their option
    //     renderer omits any value equal to its default, so `num_trials=1` with
    //     `converge=True` renders no --num-trials at all.
    const bool trialCapWasChosen = config.isOptionGiven("num-trials") || config.numTrials != 1;
    if (config.convergeTrials && !config.noInfomap && !trialCapWasChosen) {
      config.numTrials = Config::convergeDefaultMaxTrials;
    }
  }

  // The matchable state id is `physId << (ceil(log2(N)) + 1) | layerId`, so an N
  // this large makes the shift count 32 or more: undefined behaviour, which in
  // practice changed the flows even for single-digit node ids at exit 0. Bounding N
  // keeps the shift inside 32 bits; the companion check on the physical id lives in
  // StateNetwork::addStateNodeWithDeterministicId.
  void validateMatchableMultilayerIds(const Config& config)
  {
    // Local copy avoids odr-use of the constexpr member (no out-of-line definition).
    const unsigned int maxLargestLayerId = Config::maxMatchableMultilayerIds;
    if (config.matchableMultilayerIds > maxLargestLayerId) {
      throw std::runtime_error(fmt::format(FMT_STRING("--matchable-multilayer-ids {} is too large: the largest layer id must be at most {}, so the state id shift stays within 32 bits"), config.matchableMultilayerIds, maxLargestLayerId));
    }
  }

  // Each link's Markov time is the largest local scale divided by its own, and both
  // are floored at this value, so it ends up as a divisor. At 0 a node without flow
  // got an infinite scale: the directed run reported codelength nan, wrote no output
  // and exited 0. A negative value turned link flows negative.
  void validateVariableMarkovTimeMinScale(const Config& config)
  {
    if (!(config.variableMarkovTimeMinLocalScale > 0)) {
      throw std::runtime_error(fmt::format(FMT_STRING("--variable-markov-min-scale must be positive, got {:g}"), config.variableMarkovTimeMinLocalScale));
    }
  }

  void validateConvergeTrials(const Config& config)
  {
    if (!config.convergeTrials) {
      return;
    }
    if (config.parallelTrials) {
      throw std::runtime_error("--converge cannot be combined with --parallel-trials (auto-convergence needs each trial's result before deciding to continue)");
    }
    if (config.trialOffset > 0 || !config.trialResultsPath.empty()) {
      throw std::runtime_error("--converge cannot be combined with distributed sharding (--trial-offset / --trial-results); independent shards cannot coordinate a stop");
    }
  }

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  void applyAndValidateLossyInteraction(Config& config)
  {
    if (!config.lossy)
      return;

    if (config.directed || (config.flowModelIsSet && config.flowModel != FlowModel::undirected))
      throw std::runtime_error("--lossy requires undirected flow");
    // The kind of network is not known until it is read. PartitionSearch checks it then.
    if (config.haveMetaData())
      throw std::runtime_error("--lossy does not support meta data");
    if (config.recordedTeleportation || config.regularized)
      throw std::runtime_error("--lossy does not support recorded teleportation or regularization");
    if (config.variableMarkovTime || config.markovTime != 1.0)
      throw std::runtime_error("--lossy does not support Markov time scaling");
    // The rate-distortion trade-off is derived against the base map equation, and the
    // reason to reject the combination has changed with F83. Against L* it was an
    // arithmetic error: the noise credit hands back the module's naming cost
    // sum_leaf plogp(f) at coefficient +1, L* charged it at a per-module rate >= 1, and
    // the multiplier belonged INSIDE the max(0, .), so the gate fired on the wrong
    // comparison (measured on test/fixtures/networks/lossy_benchmark.net with
    // test/fixtures/clusters/lossy_benchmark.clu at lambda 1: reported 2.35214, correct
    // 2.33832).
    //
    // The generative map equation charges that cost at exactly 1, so that obstacle is
    // gone. What is not established is the rest: the trade-off's derivation assumes the
    // standard map equation's codebook structure, and noiseTopModules() /
    // getLossyRate() / getLossyDistortion() are base-flavoured. Lifting this rejection
    // is a decision backed by that work, not a side effect of changing the objective.
    //
    // Both fields read here are plain parsed flag targets (ParameterCatalog:
    // configTarget(&Config::lossy) / (&Config::nonRedundant)), so both are populated
    // before adaptDefaults() calls this — unlike the memory/multilayer check above,
    // which cannot fire from the CLI at all: configureNetworkMode() fills stateInput
    // and multilayerInput in only when the network is READ, and additionalInput has no
    // option bound to it and no writer in src/ at all, so only a library caller
    // assigning the field can make it non-empty. A parse-time rejection is the right shape for this one.
    if (config.nonRedundant)
      throw std::runtime_error("--lossy cannot be combined with --non-redundant: the rate-distortion trade-off has not been derived for the non-redundant map equation (see #1011)");

    config.twoLevel = true;
  }
#endif

  void applyNonRedundantInteraction(Config& config)
  {
    if (!config.nonRedundant)
      return;

    // The non-redundant code is implemented as a base-objective variant of the columnar
    // engine (the non-recursive search that hosts it cleanly), so --non-redundant runs
    // there.
    config.columnarSearch = true;

    // No input is excluded, and every objective except --lossy composes. L*
    // constrains which walk *steps* are possible — no immediate re-entry into the
    // module just left, no immediate exit from the one just entered — which is
    // orthogonal to which codebook a step is coded in. Higher-order dynamics (the
    // state/physical codebook) and the composable corrections (metadata, entropy
    // bias, preferred module count) therefore compose with it, through
    // ColumnarHierarchy::objectiveCorrection(), which sums them on top of whichever
    // base objective is selected.
    //
    // "Composes" is not the same as "is objective-independent", and conflating the
    // two makes a state network score differently from the same network with its states
    // merged. A correction that ADDS a term carrying its own
    // rate — metadata (charged per unit of node-visit flow), entropy bias (a node
    // count), preferred module count — contributes the identical number under either
    // base objective. A correction that SUBSTITUTES one quantity for another inside a
    // base codebook term — MemCorrection, which swaps the state-node
    // sum plogp(leafFlow) for the physical-node one — inherits that term's coefficient.
    // Both surviving objectives charge that quantity at exactly 1, so the substitution
    // is unweighted. A base objective that charges
    // it otherwise has to give the stack view a rate for each module.
    //
    // --lossy is the second kind and is rejected in applyAndValidateLossyInteraction
    // above. Its obstacle against L* was the rate; against the generative map
    // equation what is missing is the reporting layer (noiseTopModules,
    // getLossyRate/getLossyDistortion). See F38.
    //
    // Earlier cuts of this option rejected memory/multilayer input, meta data,
    // --entropy-corrected and --lossy. The first three rejections were wrong in kind,
    // not merely premature — and the memory/multilayer one could never fire from the
    // CLI at all: `stateInput`/`multilayerInput` are set by configureNetworkMode()
    // when the network is READ, which is after config validation, and no option sets
    // them. Higher-order input ran under L* the whole time. See F34 (addendum) and
    // F35 in columnar_wip/columnar-rethink-notes.md. The --lossy one was right for
    // the wrong reason: it was lifted as "composes like the others" when the
    // objective's L* form had not in fact been derived.
  }

  void applyFingerprintOnlyOutputInteraction(Config& config)
  {
    if (config.printConfigFingerprint) {
      config.noFileOutput = true;
    }
  }

  void applyRuntimeOutputInteractions(Config& config)
  {
    // Pretty is the only console rendering and is always on. --pretty/--no-pretty
    // are deprecated no-ops kept for backward compatibility; neutralize them here.
    config.prettyOutput = true;

    if (config.printAllTrials && config.numTrials < 2) {
      config.printAllTrials = false;
    }
  }

  void validateRunReportOutput(const Config& config)
  {
    if (config.memoryReport && config.timingJsonPath.empty()) {
      throw std::runtime_error("--memory-report requires --timing-json");
    }

    struct Report {
      const char* option;
      const std::string& path;
    };
    const Report reports[] = {
      { "--timing-json", config.timingJsonPath },
      { "--summary-json", config.summaryJsonPath },
      { "--manifest-json", config.runManifestPath },
    };
    const char* onStdout = nullptr;
    for (const auto& report : reports) {
      if (!isStandardOutput(report.path))
        continue;
      if (onStdout != nullptr)
        throw std::runtime_error(fmt::format(FMT_STRING("{} - and {} - cannot both write to stdout"), onStdout, report.option));
      onStdout = report.option;
    }
    if (onStdout != nullptr && !config.silent)
      throw std::runtime_error(fmt::format(FMT_STRING("{} - requires --silent"), onStdout));
  }

  void normalizeOutputDirectory(Config& config)
  {
    if (!config.haveOutput() || config.outDirectory.empty())
      return;

    if (config.outDirectory.back() != '/')
      config.outDirectory.push_back('/');
  }

  void applyOutputNameDefault(Config& config)
  {
    if (config.outName.empty()) {
      config.outName = !config.networkFile.empty() ? FileURI(config.networkFile).getName() : "no-name";
    }
  }

  void applyThreadBudgetInteraction(Config& config)
  {
    if (config.numThreadsArg.empty() || config.numThreadsArg == "auto") {
      config.numThreads = 0;
      return;
    }
    const auto invalid = []() {
      throw std::runtime_error("--num-threads must be 'auto' or a positive integer");
    };
    long value = 0;
    try {
      std::size_t consumed = 0;
      value = std::stol(config.numThreadsArg, &consumed);
      if (consumed != config.numThreadsArg.size()) {
        invalid(); // trailing garbage like "4x"
      }
    } catch (const std::invalid_argument&) {
      invalid();
    } catch (const std::out_of_range&) {
      invalid();
    }
    if (value < 1 || static_cast<unsigned long>(value) > std::numeric_limits<unsigned int>::max()) {
      invalid();
    }
    config.numThreads = static_cast<unsigned int>(value);
  }

} // namespace

void applyConfigRules(Config& config)
{
  applyOutputFormats(config);
  // The command line writes a tree if nothing else is asked for
  if (config.isCLI && !config.haveModularResultOutput())
    config.printTree = true;

  applyFingerprintOnlyOutputInteraction(config);
  applyLibraryOutputDefaults(config);
  validateRequiredCliOutput(config);
  applyOptionInteractions(config);
  validateConvergeTrials(config);
  validateMatchableMultilayerIds(config);
  validateVariableMarkovTimeMinScale(config);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  applyAndValidateLossyInteraction(config);
#endif
  applyNonRedundantInteraction(config);
  applyThreadBudgetInteraction(config);
  validateRunReportOutput(config);
  normalizeOutputDirectory(config);
  applyOutputNameDefault(config);
  applyRuntimeOutputInteractions(config);
}

} // namespace infomap
