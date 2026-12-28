/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunMetadata.h"
#include "../config/Config.h"
#include "JsonText.h"
#include "OutputPlan.h"
#include "RunMetadataJson.h"
#include "../utils/format.h"
#include "../version.h"

#include <cstdio>
#include <memory>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <utility>
#include <vector>
#include <algorithm>
#include <cstdint>

namespace infomap {

namespace {

  constexpr unsigned long long FNV_OFFSET = 14695981039346656037ull;
  constexpr unsigned long long FNV_PRIME = 1099511628211ull;
  using Json = nlohmann::ordered_json;

  void hashBytes(unsigned long long& hash, const char* data, std::streamsize size)
  {
    for (std::streamsize i = 0; i < size; ++i) {
      hash ^= static_cast<unsigned char>(data[i]);
      hash *= FNV_PRIME;
    }
  }

  std::string fnvHex(const std::string& value)
  {
    auto hash = FNV_OFFSET;
    hashBytes(hash, value.data(), static_cast<std::streamsize>(value.size()));
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << hash;
    return out.str();
  }

  Json outputArtifactsJson(const Config& config)
  {
    Json json = Json::array();
    const auto appendArtifact = [&](const std::string& key, const std::string& path) {
      Json artifact;
      artifact["key"] = key;
      artifact["path"] = path;
      json.push_back(std::move(artifact));
    };
    for (auto phase : { OutputPhase::BeforeFlow, OutputPhase::AfterFlow, OutputPhase::AfterPartition }) {
      for (const auto& output : planOutputArtifacts(config, phase))
        appendArtifact(output.resultKey, output.filename);
    }
    for (const auto& report : planReportArtifacts(config))
      appendArtifact(report.resultKey, report.path);
    return json;
  }

} // namespace

nlohmann::ordered_json configJson(const Config& config)
{
  Json json;

  // Input identity (path, size, content) is captured separately by the input
  // fingerprints -- network, cluster data and metadata each get one in the
  // manifest and the artifact headers; the config fingerprint covers
  // only algorithm-affecting settings. That makes it stable across paths for
  // the *network* alone: the cluster-data and meta-data paths are still fields
  // below, so moving either of those unchanged files does change this
  // fingerprint. Their identities are published beside it, so a consumer that
  // wants path-independence can compare hashes instead.
  //
  // How the trial budget is *divided* is deliberately excluded -- numTrials and
  // trialOffset name which slice of one budget a run executed, not what it
  // executed. infomap.merge requires all shards of a run to share this
  // fingerprint, and shards differ in exactly those two fields, so including
  // them would reject every legitimate distributed run. The base seed is
  // included, and seeding is per-trial and offset-derived (see
  // RunSession::trialSeed), so shards that agree here really are slices of the
  // same sequence of trials.
  //
  // Output-only settings are excluded because they cannot change the result.
  json["additional_input_count"] = config.additionalInput.size();
  json["flow_model"] = flowModelToString(config.flowModel);
  json["directed"] = config.directed;
  json["seed"] = config.seedToRandomNumberGenerator;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  json["lossy"] = config.lossy;
  json["lossy_lambda"] = config.lossyLambda;
#endif
  json["two_level"] = config.twoLevel;
  json["no_infomap"] = config.noInfomap;
  json["regularized"] = config.regularized;
  json["regularization_strength"] = config.regularizationStrength;
  json["intra_regularization_strength"] = config.intraRegularizationStrength;
  json["inter_regularization_strength"] = config.interRegularizationStrength;
  json["multilayer_skip_absent_nodes"] = config.multilayerSkipAbsentNodes;
  json["recorded_teleportation"] = config.recordedTeleportation;
  json["teleportation_probability"] = config.teleportationProbability;
  json["markov_time"] = config.markovTime;
  json["variable_markov_time"] = config.variableMarkovTime;
  json["variable_markov_damping"] = config.variableMarkovTimeDamping;
  json["variable_markov_min_scale"] = config.variableMarkovTimeMinLocalScale;
  json["entropy_corrected"] = config.entropyBiasCorrection;
  json["entropy_correction_strength"] = config.entropyBiasCorrectionMultiplier;
  json["use_node_weights_as_flow"] = config.useNodeWeightsAsFlow;
  json["teleport_to_nodes"] = config.teleportToNodes;
  json["weight_threshold"] = config.weightThreshold;
  json["no_self_links"] = config.noSelfLinks;
  json["node_limit"] = config.nodeLimit;
  json["matchable_multilayer_ids"] = config.matchableMultilayerIds;
  json["bipartite"] = config.bipartite;
  json["bipartite_teleportation"] = config.bipartiteTeleportation;
  json["bipartite_map_equation"] = config.bipartiteMapEquation;
  json["node_type_flipping_rate"] = config.nodeTypeFlippingRate;
  json["cluster_data"] = config.clusterDataFile;
  // Whether that initial partition is kept or optimized away, and where nodes the file
  // does not mention end up: both change the partition, so shards that disagree on them must not merge.
  json["cluster_data_is_hard"] = config.clusterDataIsHard;
  json["assign_to_neighbouring_module"] = config.assignToNeighbouringModule;
  json["meta_data"] = config.metaDataFile;
  json["meta_data_rate"] = config.metaDataRate;
  json["meta_data_unweighted"] = config.unweightedMetaData;
  json["preferred_number_of_modules"] = config.preferredNumberOfModules;
  json["preferred_number_of_levels"] = config.preferredNumberOfLevels;
  json["preferred_number_of_levels_strength"] = config.preferredNumberOfLevelsStrength;
  json["parallel_trials"] = config.parallelTrials;
  json["converge_trials"] = config.convergeTrials;
  json["inner_parallelization"] = config.innerParallelization;
  json["core_loop_limit"] = config.coreLoopLimit;
  json["core_level_limit"] = config.levelAggregationLimit;
  json["tune_iteration_limit"] = config.tuneIterationLimit;
  json["core_loop_codelength_threshold"] = config.minimumCodelengthImprovement;
  json["tune_iteration_relative_threshold"] = config.minimumRelativeTuneIterationImprovement;
  json["max_flow_iterations"] = config.maxFlowIterations;
  json["min_flow_iterations"] = config.minFlowIterations;
  json["flow_tolerance"] = config.flowTolerance;
  json["prefer_modular_solution"] = config.preferModularSolution;
  json["num_random_moves"] = config.numRandomMoves;
  json["max_degree_for_random_moves"] = config.maxDegreeForRandomMoves;
  json["skip_adjust_bipartite_flow"] = config.skipAdjustBipartiteFlow;
  json["markov_time_no_self_links"] = config.markovTimeNoSelfLinks;
  json["multilayer_relax_rate"] = config.multilayerRelaxRate;
  json["multilayer_relax_limit"] = config.multilayerRelaxLimit;
  json["multilayer_relax_limit_up"] = config.multilayerRelaxLimitUp;
  json["multilayer_relax_limit_down"] = config.multilayerRelaxLimitDown;
  json["multilayer_js_relax_rate"] = config.multilayerJSRelaxRate;
  json["multilayer_relax_to_self"] = config.multilayerRelaxToSelf;
  json["multilayer_layerwise_start"] = config.multilayerLayerwiseStart;
  json["multilayer_relax_by_jsd"] = config.multilayerRelaxByJensenShannonDivergence;
  json["multilayer_js_relax_limit"] = config.multilayerJSRelaxLimit;
  json["no_coarse_tune"] = config.noCoarseTune;
  json["only_super_modules"] = config.onlySuperModules;
  json["fast_hierarchical_solution"] = config.fastHierarchicalSolution;
  json["randomize_core_loop_limit"] = config.randomizeCoreLoopLimit;
  json["minimum_single_node_codelength_improvement"] = config.minimumSingleNodeCodelengthImprovement;

  // The columnar engine is a different search, and the non-redundant code a different objective,
  // so runs that differ only in these must not share a fingerprint
  json["columnar"] = config.columnarSearch;
  json["non_redundant"] = config.nonRedundant;

  return json;
}

std::string canonicalConfigJson(const Config& config) { return jsonText(configJson(config)); }

std::string configFingerprint(const Config& config)
{
  return fnvHex(canonicalConfigJson(config));
}

InputIdentity inputIdentity(const std::string& path)
{
  if (path.empty())
    return {};

  struct stat info;
  if (stat(path.c_str(), &info) != 0) {
    // Not an error here: a missing --cluster-data or network file is reported
    // by the reader that opens it, as a parse error the bindings classify
    // (NetworkParseError). Capturing identity first must not change that.
    return {};
  }

  return InputFile(path).identity();
}

nlohmann::ordered_json identityJson(const InputIdentity& identity)
{
  Json json;
  if (!identity.known())
    return json;
  json["path"] = identity.path;
  json["size"] = identity.size;
  json["mtime"] = identity.mtime;
  json["hash"] = identity.hash;
  return json;
}

std::string networkFingerprint(const std::string& path)
{
  return inputIdentity(path).hash;
}

std::string runManifestJson(const Config& config, const RunIdentities& identities)
{
  Json json;
  json["version"] = INFOMAP_VERSION;
  json["command"] = config.parsedString;
  json["num_trials"] = config.numTrials;
  json["config"] = configJson(config);
  json["config_fingerprint"] = identities.configFingerprint.empty() ? configFingerprint(config) : identities.configFingerprint;
  // The identities the run captured when it started, not a re-hash of whatever
  // the paths point at now: re-reading could disagree if a file changed since,
  // and a network built through the bindings has no path in the config to
  // re-read at all.
  json["input"] = identityJson(identities.input);
  // Every file that changes the published partition, not only the network,
  // so that two runs on different files can be told apart.
  json["cluster_data"] = identityJson(identities.clusterData);
  json["meta_data"] = identityJson(identities.metaData);
  json["outputs"] = outputArtifactsJson(config);
  return jsonText(json) + '\n';
}

std::string runManifestJson(const Config& config)
{
  RunIdentities identities;
  identities.input = inputIdentity(config.networkFile);
  identities.clusterData = inputIdentity(config.clusterDataFile);
  identities.metaData = inputIdentity(config.metaDataFile);
  return runManifestJson(config, identities);
}

} // namespace infomap
