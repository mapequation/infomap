/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunWarnings.h"
#include "../config/Config.h"
#include "../network/ClusterMap.h"
#include "../network/Network.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <string>

namespace infomap {

namespace {

  // Only options the caller gave are checked, not fields that hold a default.
  void warnIfGiven(const Config& config, const std::string& option, const std::string& reason)
  {
    if (config.isOptionGiven(option))
      Console::warn(0, "--{} has no effect on this run: {}.", option, reason);
  }

  void warnAboutTeleportationOptions(const Config& config)
  {
    const bool regularized = config.usesRegularizedFlow();
    if (config.flowModel == FlowModel::directed && !regularized)
      return;

    const std::string reason = regularized
        ? "the prior network of --regularized sets how often and where the walk teleports"
        : fmt::format(FMT_STRING("the {} flow model does not teleport"), text::stringify(config.flowModel));
    warnIfGiven(config, "teleportation-probability", reason);
    warnIfGiven(config, "to-nodes", reason);
  }

  // The relax rate and limits only shape inter-layer links that are simulated by relaxation. A
  // single layer has none, except that --multilayer-relax-by-jsd changes its links all the same.
  void warnAboutMultilayerOptions(const Config& config, const Network& network)
  {
    const bool severalLayers = config.isMultilayerNetwork() && network.numLayers() > 1;
    const bool simulated = network.haveSimulatedInterLayerLinks();
    const std::string notRelaxed = severalLayers
        ? "the input gives the links between layers, so none are made by relaxation"
        : "the network does not have several layers";
    const std::string byPrior = "the prior network of --regularized sets the links between layers";

    if (!severalLayers || !network.isExpandedFromLayers())
      warnIfGiven(config, "multilayer-relax-to-self", notRelaxed);
    else if (config.regularized)
      warnIfGiven(config, "multilayer-relax-to-self", "the regularized flow follows the links between layers to where they lead within the layer");

    if (!severalLayers || !simulated) {
      for (const char* option : { "multilayer-relax-rate", "multilayer-relax-limit", "multilayer-relax-limit-up", "multilayer-relax-limit-down" })
        warnIfGiven(config, option, notRelaxed);
    } else if (config.regularized) {
      warnIfGiven(config, "multilayer-relax-rate", byPrior);
    }

    if (!simulated)
      warnIfGiven(config, "multilayer-relax-by-jsd", notRelaxed);
    else if (config.regularized)
      warnIfGiven(config, "multilayer-relax-by-jsd", byPrior);
  }

  // Options that only adjust what another option turns on.
  void warnAboutOptionsWithoutTheirCompanion(const Config& config, bool haveInitialPartition)
  {
    const auto needs = [&config](bool haveCompanion, const std::string& option, const std::string& companion) {
      if (!haveCompanion)
        warnIfGiven(config, option, fmt::format(FMT_STRING("it needs {}"), companion));
    };
    needs(haveInitialPartition, "assign-to-neighbouring-module", "an initial partition, as from --cluster-data");
    needs(config.haveMetaData(), "meta-data-rate", "--meta-data");
    needs(config.haveMetaData(), "meta-data-unweighted", "--meta-data");
    needs(config.isBipartite(), "bipartite-map-equation", "bipartite input");
    needs(config.bipartiteMapEquation, "node-type-flipping-rate", "--bipartite-map-equation");
    needs(config.entropyBiasCorrection, "entropy-correction-strength", "--entropy-corrected");
    needs(config.regularized, "regularization-strength", "--regularized");
    needs(config.regularized && config.isMultilayerNetwork(), "intra-regularization-strength", "--regularized and multilayer input");
    needs(config.regularized && config.isMultilayerNetwork(), "inter-regularization-strength", "--regularized and multilayer input");
    needs(config.variableMarkovTime, "variable-markov-damping", "--variable-markov-time");
    needs(config.variableMarkovTime, "variable-markov-min-scale", "--variable-markov-time");
    needs(config.preferredNumberOfLevels != 0, "preferred-number-of-levels-strength", "--preferred-number-of-levels");
  }

  // The objective that the input selects, or that another option does, may not have the term
  // that an option adjusts. The columnar search adds the terms to each other instead.
  void warnAboutObjectiveOptions(const Config& config, bool objectiveHasParameters)
  {
    if (config.columnarSearch)
      return;

    if (!objectiveHasParameters) {
      // Worded from the objective, not from the input: the condition is which objective
      // makeOptimizer selected, and state, multilayer and meta-data input are the common way to
      // select another one but not the only way -- --lossy does it on an ordinary network too, and
      // its own validation does not reject these options. The banner above the warning names the
      // objective in use, so the message does not have to.
      if (config.entropyBiasCorrection)
        Console::warn(0, "--entropy-corrected has no effect on this run: the entropy bias correction is implemented by the ordinary map equation only, and this run uses a different objective. The run optimizes and reports the uncorrected codelength.");
      if (config.preferredNumberOfModules != 0)
        Console::warn(0, "--preferred-number-of-modules has no effect on this run: the module-count preference is implemented by the ordinary map equation only, and this run uses a different objective.");
    }

    if (config.haveMetaData() && (config.haveMemory() || config.isMultilayerNetwork())) {
      // makeOptimizer tests haveMetaData() before haveMemory(), so meta-data wins and the run is
      // scored by a first-order objective with no physical-node codebook -- the aggregation that
      // makes this a memory network does not enter the objective at all.
      Console::warn(0, "--meta-data takes precedence over higher-order input: the run optimizes the meta-data objective over state nodes, without the physical-node codebook of the higher-order map equation. The higher-order structure affects the network, not the objective.");
    }
  }

  // Options that the columnar search does not have, or that a run with it does not reach
  void warnAboutColumnarOptions(const Config& config, bool haveInitialPartition, bool objectiveHasParameters)
  {
    if (!config.columnarSearch)
      return;
    if (config.preferredNumberOfLevels != 0)
      Console::warn(0, "--preferred-number-of-levels has no effect with --columnar (the columnar up-build has no depth-preference bias); ignoring it.");
    for (const char* option : { "core-loop-limit", "core-level-limit", "core-loop-codelength-threshold" })
      warnIfGiven(config, option, "the columnar search has limits of its own");
    // The stack cannot hold a tree without modules, so that is scored by the objective, which has
    // the term for the number of modules added to it, but not the entropy correction
    if (config.noInfomap && !haveInitialPartition && config.entropyBiasCorrection && !objectiveHasParameters)
      Console::warn(0, "--entropy-corrected has no effect on this run: without an input partition, --no-infomap scores the partition with no modules, which the columnar engine leaves to the objective of the tree engine, and that objective implements the entropy bias correction for the ordinary map equation only. The run reports the uncorrected codelength.");
  }

  void warnAboutFlowOptions(const Config& config)
  {
    // Recorded teleportation needs a walk that teleports (recordsTeleportation). --regularized sets
    // the option itself, so that warning covers both where the flow model ignores them.
    const auto model = config.flowModel;
    if (config.regularized && !config.usesRegularizedFlow() && config.isMultilayerNetwork())
      Console::warn(0, "--regularized only sets the links between layers with the {} flow model: the regularized flow is implemented for the directed and undirected models only. The run uses the {} flow on those links and reports the codelength without the prior.", text::stringify(model), text::stringify(model));
    else if (config.regularized && !config.usesRegularizedFlow())
      Console::warn(0, "--regularized has no effect with the {} flow model: the regularized flow is implemented for the directed and undirected models only. The run uses the {} flow and reports the codelength without the prior.", text::stringify(model), text::stringify(model));
    else if (config.recordedTeleportation && !config.recordsTeleportation())
      Console::warn(0, "--recorded-teleportation has no effect with the {} flow model: it does not teleport, so there are no teleportation steps to record. The run optimizes and reports the codelength without them.", text::stringify(model));
  }

} // namespace

void warnAboutDuplicateIds(const DuplicateClusterIds& duplicates, const Config& config)
{
  if (!duplicates.any()) {
    return;
  }

  const bool fromFile = !config.clusterDataFile.empty();
  const auto source = fromFile ? fmt::format(FMT_STRING("'{}'"), config.clusterDataFile) : std::string("the initial partition");
  const auto* idPhrase = duplicates.ids == 1 ? "id appears" : "ids appear";
  const auto* rowPhrase = duplicates.rows == 1 ? "row" : "rows";

  if (!duplicates.anyConflicting()) {
    // Every repeat agrees on the module, so no row replaces another and the reader
    // ends up with exactly the partition the file describes. Still worth saying:
    // a clu file is meant to have one row per node.
    Console::warn(0,
                  "{} node {} more than once in {}, {} repeated {} in all, but every repeat gives the same module. "
                  "The partition is unaffected.",
                  duplicates.ids,
                  idPhrase,
                  source,
                  duplicates.rows,
                  rowPhrase);
    return;
  }

  // haveMemory() describes the network, not the file, so the higher-order advice
  // says what repeats by construction without asserting that this is that file:
  // a malformed state clu reaches this branch too.
  const auto* advice = !fromFile
      ? "An initial partition has one module per node, so the last row wins and the earlier assignments are discarded. "
        "The codelength below is for the partition that survived, not for the one given."
      : config.haveMemory()
      ? "On a higher-order network the physical clu repeats ids by construction -- it has one row per "
        "(physical node, module) pair, and overlapping modules are not a partition. If that is this file, use "
        "the state clu (_states.clu) instead; if this already is the state clu, the repeats are in the file."
      : "A clu file has one row per node, so the last row read wins and the earlier assignments are discarded. "
        "The codelength below is for the partition that survived, not for the one in the file.";

  // The leading counts are the totals, or a file that mixes a verbatim repeat with
  // a conflicting one undercounts what the sentence claims to summarize. The
  // conflicting rows are then named as the subset they are.
  Console::warn(0,
                "{} node {} more than once in {}: {} repeated {}, {} of which changed an id's module, and node {} alone has {} rows. {}",
                duplicates.ids,
                idPhrase,
                source,
                duplicates.rows,
                rowPhrase,
                duplicates.conflictingRows,
                duplicates.exampleId,
                duplicates.maxRowsForOneId,
                advice);
}

void warnAboutOptionsNotApplied(const Config& config, const Network& network, bool haveInitialPartition, bool objectiveHasParameters)
{
  // Nothing has read the setting since version 1.0
  warnIfGiven(config, "node-limit", "Infomap reads all nodes");
  warnAboutObjectiveOptions(config, objectiveHasParameters);
  warnAboutColumnarOptions(config, haveInitialPartition, objectiveHasParameters);
  warnAboutFlowOptions(config);
  warnAboutTeleportationOptions(config);
  warnAboutMultilayerOptions(config, network);
  warnAboutOptionsWithoutTheirCompanion(config, haveInitialPartition);
}

void warnAboutLinksNotLeftOut(const Config& config, const Network& network)
{
  const auto warnIfAny = [&network](const char* option, double weightThreshold, bool noSelfLinks) {
    if (network.haveLinksThatAreLeftOutBy(weightThreshold, noSelfLinks))
      Console::warn(0, "--{} has no effect on the links that the network already has. It leaves links out as they are added, so set it before that.", option);
  };
  warnIfAny("weight-threshold", config.weightThreshold, false);
  warnIfAny("no-self-links", 0.0, config.noSelfLinks);
}

// The start within the layers reads the layers from links that the search makes on demand
// from their factored form, and it starts from the nodes. A run without either goes on as
// one without the option, so it says that the option is not applied.
void warnAboutLayerwiseStartNotApplied(const Config& config, bool haveFactoredLinks, bool haveInitialPartition)
{
  if (!config.multilayerLayerwiseStart || config.noInfomap)
    return;
  if (config.columnarSearch) {
    Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the columnar search starts on all links.");
    return;
  }
  if (!haveFactoredLinks) {
    Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the start within the layers is implemented for multilayer input with intra-layer links only that relax by node strength to all layers, with the directed or undirected flow model. It is not implemented with a relax limit, --multilayer-relax-to-self, --multilayer-relax-by-jsd, --weight-threshold, --inner-parallelization, --variable-markov-time, --lossy or state ids with wide gaps. The search starts on all links.");
    return;
  }
  if (haveInitialPartition)
    Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the search starts from the modules it is given, not from the nodes.");
}

} // namespace infomap
