/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include <nlohmann/json.hpp>

#include "ParameterCatalog.h"
#include "ParameterSpecBuilder.h"
#include "Config.h"
#include "OutputFormats.h"
#include "ShellCompletion.h"

#include <utility>

namespace infomap {

namespace {

  using Json = nlohmann::ordered_json;

  ParameterSpecBuilder param() { return {}; }

} // namespace

const std::vector<ParameterSpec>& parameterCatalog()
{
  static const std::vector<ParameterSpec> parameters = {
    param()
        .shortName('h')
        .longName("help")
        .description("Prints this help message. Use -hh to show advanced options.")
        .group(OptionGroup::About)
        .incremental()
        .defaultValue("false")
        .renderPolicy("repeated_short"),
    param()
        .shortName('V')
        .longName("version")
        .description("Display program version information.")
        .group(OptionGroup::About)
        .defaultValue("false"),
    param()
        .longName("completion")
        .description("Print shell completion script for bash or zsh.")
        .argument(ArgType::option)
        .group(OptionGroup::About)
        .choices(completionShells())
        .hideFromJson(),
    param()
        .longName("network_file")
        .description("Network file to read. Infomap assumes link-list format unless the file starts with a Pajek heading: one link per line as 'source target [weight]', with integer node ids separated by whitespace and # for comments. Header rows, commas and node names are not read; a Pajek *Vertices section names nodes.")
        .group(OptionGroup::Input)
        .cliOnly()
        .hideFromJson()
        .argumentTarget(&Config::networkFile),
    param()
        .longName("input")
        .description("Network file to read. Infomap assumes link-list format unless the file starts with a Pajek heading: one link per line as 'source target [weight]', with integer node ids separated by whitespace and # for comments. Header rows, commas and node names are not read; a Pajek *Vertices section names nodes.")
        .argument(ArgType::path)
        .group(OptionGroup::Input)
        .libraryOnly()
        .hideFromJson()
        .configTarget(&Config::networkFile),
    param()
        .longName("skip-adjust-bipartite-flow")
        .description("Keep flow on bipartite nodes instead of distributing it to primary nodes.")
        .group(OptionGroup::Input)
        .advanced()
        .configTarget(&Config::skipAdjustBipartiteFlow),
    param()
        .longName("bipartite-teleportation")
        .description("Use bipartite teleportation instead of the default two-step unipartite teleportation.")
        .group(OptionGroup::Input)
        .advanced()
        .configTarget(&Config::bipartiteTeleportation),
    param()
        .longName("weight-threshold")
        .description("Ignore input links with weight below this threshold.")
        .argument(ArgType::number)
        .group(OptionGroup::Input)
        .advanced()
        .defaultValue("0")
        .min("0")
        .configTarget(&Config::weightThreshold),
    param()
        .shortName('k')
        .longName("include-self-links")
        .description("DEPRECATED. Self-links are included by default; use --no-self-links to exclude them.")
        .group(OptionGroup::Input)
        .advanced()
        .hidden()
        .parsedTarget(&ParsedParameterSet::deprecatedIncludeSelfLinks),
    param()
        .longName("no-self-links")
        .description("Exclude self-links from the input network.")
        .group(OptionGroup::Input)
        .advanced()
        .defaultValue("false")
        .renderPolicy("deprecated_alias_target")
        .configTarget(&Config::noSelfLinks),
    param()
        .longName("node-limit")
        .description("Read only nodes up to this node id and ignore links connected to higher node ids.")
        .argument(ArgType::integer)
        .group(OptionGroup::Input)
        .advanced()
        .defaultValue("0")
        .min("1")
        .configTarget(&Config::nodeLimit),
    param()
        .longName("matchable-multilayer-ids")
        .description("Construct state ids from node ids and layer ids that stay comparable across networks. Set at least to the largest layer id among networks to match.")
        .argument(ArgType::integer)
        .group(OptionGroup::Input)
        .advanced()
        .defaultValue("0")
        .min("1")
        .configTarget(&Config::matchableMultilayerIds),
    param()
        .shortName('c')
        .longName("cluster-data")
        .description("Read an initial partition from a clu file or a hierarchy from a tree/ftree file. Tree input may use physical or state nodes for higher-order networks.")
        .argument(ArgType::path)
        .group(OptionGroup::Input)
        .configTarget(&Config::clusterDataFile),
    param()
        .longName("assign-to-neighbouring-module")
        .description("With --cluster-data, assign nodes missing module ids to a neighboring node's module when possible.")
        .group(OptionGroup::Input)
        .advanced()
        .configTarget(&Config::assignToNeighbouringModule),
    param()
        .longName("meta-data")
        .description("Read metadata to encode from a clu-format file.")
        .argument(ArgType::path)
        .group(OptionGroup::Input)
        .advanced()
        .configTarget(&Config::metaDataFile),
    param()
        .longName("meta-data-rate")
        .description("With --meta-data, set the metadata encoding rate. The default encodes metadata at each step.")
        .argument(ArgType::number)
        .group(OptionGroup::Input)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::metaDataRate),
    param()
        .longName("meta-data-unweighted")
        .description("With --meta-data, encode metadata without weighting by node flow.")
        .group(OptionGroup::Input)
        .advanced()
        .configTarget(&Config::unweightedMetaData),
    param()
        .longName("no-infomap")
        .description("Skip optimization. Use this to calculate codelength for --cluster-data or to print non-modular statistics.")
        .group(OptionGroup::Input)
        .configTarget(&Config::noInfomap),
    param()
        .longName("out-name")
        .description("Base name for output files, for example [out_directory]/[out-name].tree.")
        .argument(ArgType::string)
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::outName),
    param()
        .shortName('0')
        .longName("no-file-output")
        .description("Do not write output files.")
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::noFileOutput),
    param()
        .longName("tree")
        .description("Write the modular hierarchy to a tree file. Enabled by default when no other output format is selected.")
        .group(OptionGroup::Output)
        .configTarget(&Config::printTree),
    param()
        .longName("ftree")
        .description("Write the modular hierarchy and aggregated links between nested modules to an ftree file. Used by Network Navigator.")
        .group(OptionGroup::Output)
        .configTarget(&Config::printFlowTree),
    param()
        .longName("clu")
        .description("Write top-level module ids for each node to a clu file.")
        .group(OptionGroup::Output)
        .configTarget(&Config::printClu),
    param()
        .longName("clu-level")
        .description("With --clu or --output clu, write module ids at this depth from the root. Use -1 for bottom-level modules.")
        .argument(ArgType::integer)
        .group(OptionGroup::Output)
        .advanced()
        .defaultValue("1")
        .min("-1")
        .configTarget(&Config::cluLevel),
    param()
        .shortName('o')
        .longName("output")
        .description("Write selected output formats as a comma-separated list without spaces, e.g. -o clu,tree,ftree. Options: clu, tree, ftree, newick, json, csv, network, states, flow.")
        .argument(ArgType::list)
        .group(OptionGroup::Output)
        .advanced()
        .choices(outputFormatNames())
        .renderPolicy("comma_list")
        .configTarget(&Config::outputFormats),
    param()
        .longName("hide-bipartite-nodes")
        .description("Hide bipartite nodes in output by projecting the solution to primary nodes.")
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::hideBipartiteNodes),
    param()
        .longName("print-all-trials")
        .description("Write each trial to separate output files. Has effect only when --num-trials is greater than 1.")
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::printAllTrials),
    param()
        .longName("no-overwrite")
        .description("Fail with an output error if any target output file already exists. By default existing files are replaced.")
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::noOverwriteOutput),
    param()
        .longName("print-config-fingerprint")
        .description("Print the canonical configuration fingerprint and exit.")
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::printConfigFingerprint),
    param()
        .longName("timing-json")
        .description("Write machine-readable run timing JSON to this path. Use - for stdout.")
        .argument(ArgType::path)
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::timingJsonPath),
    param()
        .longName("summary-json")
        .description("Write machine-readable final run summary JSON to this path. Use - for stdout.")
        .argument(ArgType::path)
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::summaryJsonPath),
    param()
        .longName("manifest-json")
        .description("Write a machine-readable run manifest JSON to this path. Use - for stdout.")
        .argument(ArgType::path)
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::runManifestPath),
    param()
        .longName("memory-report")
        .description("Include peak RSS and best-effort bytes per node/link estimates in timing JSON. Requires --timing-json.")
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::memoryReport),
    param()
        .shortName('2')
        .longName("two-level")
        .description("Optimize a two-level partition instead of the default multi-level hierarchy.")
        .group(OptionGroup::Algorithm)
        .configTarget(&Config::twoLevel),
    param()
        .shortName('f')
        .longName("flow-model")
        .description("Choose how Infomap derives flow from the input links. Options: undirected, directed, undirdir, outdirdir, rawdir, precomputed.")
        .argument(ArgType::option)
        .group(OptionGroup::Algorithm)
        .choices(flowModelNames())
        .parsedTarget(&ParsedParameterSet::flowModelArg),
    param()
        .shortName('d')
        .longName("directed")
        .description("Treat input links as directed. Shorthand for --flow-model directed.")
        .group(OptionGroup::Algorithm)
        .defaultValue("false")
        .renderPolicy("directed_alias")
        .configTarget(&Config::directed),
    param()
        .shortName('e')
        .longName("recorded-teleportation")
        .description("When teleportation is used to calculate flow, also record teleportation steps in the codelength.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::recordedTeleportation),
    param()
        .longName("use-node-weights-as-flow")
        .description("Use node weights from the API or Pajek node records as normalized node flow.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::useNodeWeightsAsFlow),
    param()
        .longName("to-nodes")
        .description("Teleport to nodes instead of links. Uses uniform node weights unless node weights are provided.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::teleportToNodes),
    param()
        .shortName('p')
        .longName("teleportation-probability")
        .description("Set the probability of teleporting to a random node or link when calculating flow.")
        .argument(ArgType::probability)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("0.15")
        .range("0", "1")
        .configTarget(&Config::teleportationProbability),
    param()
        .longName("max-flow-iterations")
        .description("Cap the power iteration used to calculate flow (directed and regularized flow models) at this many iterations. 0 sets no cap: the iteration runs until --flow-tolerance is met or the change in flow stops falling.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("0")
        .min("0")
        .configTarget(&Config::maxFlowIterations),
    param()
        .longName("min-flow-iterations")
        .description("Require at least this many power iterations before the flow calculation can converge, even if --flow-tolerance is already met.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("50")
        .min("0")
        .configTarget(&Config::minFlowIterations),
    param()
        .longName("flow-tolerance")
        .description("Convergence tolerance for the power iteration used to calculate flow. Iteration stops once the per-iteration change in flow drops to or below this value, after --min-flow-iterations have run, or once that change has stopped falling.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1e-15")
        .min("0")
        .configTarget(&Config::flowTolerance),
    param()
        .longName("regularized")
        .description("Add a fully connected Bayesian prior network to reduce overfitting to missing links. Activates --recorded-teleportation.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::regularized),
    param()
        .longName("regularization-strength")
        .description("Scale the relative strength of the Bayesian prior network used by --regularized.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::regularizationStrength),
    param()
        .longName("intra-regularization-strength")
        .description("Scale the intra-layer part of the multilayer prior used by --regularized, relative to --regularization-strength. Set to 0 to regularize only between layers.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::intraRegularizationStrength),
    param()
        .longName("inter-regularization-strength")
        .description("Scale the inter-layer part of the multilayer prior used by --regularized, relative to --regularization-strength. Set to 0 to leave the layers uncoupled.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::interRegularizationStrength),
    param()
        .longName("multilayer-skip-absent-nodes")
        .description("Treat a physical node's absence from a layer as real rather than unobserved, so the prior network of --regularized spans only the nodes each layer holds.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::multilayerSkipAbsentNodes),
    param()
        .longName("bipartite-map-equation")
        .description("Use the bipartite map equation on bipartite input. It remembers which side of the network the walker is on, and has a codebook for each side of a module. Needs undirected flow, and keeps the flow on both sides as --skip-adjust-bipartite-flow does.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::bipartiteMapEquation),
    param()
        .longName("node-type-flipping-rate")
        .description("Set how often --bipartite-map-equation mistakes the side of the network. 0 is full memory of the node types and 0.5 is none, as in the standard map equation.")
        .argument(ArgType::probability)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("0")
        .range("0", "1")
        .configTarget(&Config::nodeTypeFlippingRate),
    param()
        .longName("entropy-corrected")
        .description("Correct for negative entropy bias in small samples, especially solutions with many modules.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::entropyBiasCorrection),
    param()
        .longName("entropy-correction-strength")
        .description("Scale the default correction used by --entropy-corrected.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::entropyBiasCorrectionMultiplier),
    param()
        .longName("markov-time")
        .description("Scale link flow to change the cost of moving between modules. Higher values result in fewer modules.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::markovTime),
    param()
        .longName("variable-markov-time")
        .description("Vary Markov time locally to reduce overpartitioning in sparse areas while keeping higher resolution in dense areas.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::variableMarkovTime),
    param()
        .longName("variable-markov-damping")
        .description("With --variable-markov-time, set damping between local effective degree (0) and local entropy (1).")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .range("0", "1")
        .configTarget(&Config::variableMarkovTimeDamping),
    param()
        .longName("variable-markov-min-scale")
        .description("With --variable-markov-time, set the minimum local scale for zero-entropy nodes. Local Markov time is max scale divided by local scale.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .configTarget(&Config::variableMarkovTimeMinLocalScale),
    param()
        .longName("preferred-number-of-modules")
        .description("Penalize solutions by how far their number of modules differs from this value.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("0")
        .min("1")
        .configTarget(&Config::preferredNumberOfModules),
    param()
        .longName("preferred-number-of-levels")
        .description("Soft preference for the depth of the hierarchy. Steering to a shallower depth is reliable at a small codelength cost; deeper is best-effort, bounded by what the optimizer proposes. No-op with --two-level or strength 0.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("0")
        .min("1")
        .configTarget(&Config::preferredNumberOfLevels),
    param()
        .longName("preferred-number-of-levels-strength")
        .description("Scale the strength of --preferred-number-of-levels. 0 disables the preference; larger values increase the cost of deviating from the preferred depth.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::preferredNumberOfLevelsStrength),
    param()
        .longName("multilayer-relax-rate")
        .description("Set the probability of relaxing from a state node to neighboring layers instead of staying in the current layer.")
        .argument(ArgType::probability)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("0.15")
        .range("0", "1")
        .configTarget(&Config::multilayerRelaxRate),
    param()
        .longName("multilayer-relax-limit")
        .description("Limit relaxation to this many neighboring layer ids in each direction. Use a negative value to allow relaxation to any layer.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("-1")
        .configTarget(&Config::multilayerRelaxLimit),
    param()
        .longName("multilayer-relax-limit-up")
        .description("Limit relaxation upward to this many higher neighboring layer ids. Use a negative value to allow relaxation to any higher layer.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("-1")
        .configTarget(&Config::multilayerRelaxLimitUp),
    param()
        .longName("multilayer-relax-limit-down")
        .description("Limit relaxation downward to this many lower neighboring layer ids. Use a negative value to allow relaxation to any lower layer.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("-1")
        .configTarget(&Config::multilayerRelaxLimitDown),
    param()
        .longName("multilayer-relax-by-jsd")
        .description("Weight multilayer relaxation by out-link similarity measured with Jensen-Shannon divergence.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::multilayerRelaxByJensenShannonDivergence),
    param()
        .longName("multilayer-relax-to-self")
        .description("On relaxation, link a state node to its own physical node in the target layer instead of spreading to its out-neighbors. Builds a smaller state network with the same flow as the default.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::multilayerRelaxToSelf),
    param()
        .longName("multilayer-layerwise-start")
        .description("Start the search within each layer: state nodes first join modules of their own layer only, and the search then goes on across the layers. Faster on many layers with a low relax rate, but can find a worse partition when the layers are strongly coupled. For multilayer input with intra-layer links only, relaxed by node strength without a relax limit.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::multilayerLayerwiseStart),
    param()
        .shortName('s')
        .longName("seed")
        .description("Set the random number generator seed for reproducible results.")
        .argument(ArgType::integer)
        .group(OptionGroup::Accuracy)
        .defaultValue("123")
        .min("0")
        .configTarget(&Config::seedToRandomNumberGenerator),
    param()
        .shortName('N')
        .longName("num-trials")
        .description("Run this many independent trials and keep the best solution.")
        .argument(ArgType::integer)
        .group(OptionGroup::Accuracy)
        .defaultValue("1")
        .min("1")
        .configTarget(&Config::numTrials),
    param()
        .shortName('M')
        .longName("core-loop-limit")
        .description("Limit how many core loops try to move each node to the best module.")
        .argument(ArgType::integer)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("10")
        .min("1")
        .configTarget(&Config::coreLoopLimit),
    param()
        .shortName('L')
        .longName("core-level-limit")
        .description("Limit how many times core loops are reapplied to the aggregated modular network to find larger structures. 0 means no limit.")
        .argument(ArgType::integer)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("0")
        .min("0")
        .configTarget(&Config::levelAggregationLimit),
    param()
        .shortName('T')
        .longName("tune-iteration-limit")
        .description("Limit the main tuning iterations: fine/coarse-tune sweeps in the two-level partition algorithm, or interior-layer refinement sweeps in the classic columnar search (--columnar-classic). 0 means no limit (run until convergence).")
        .argument(ArgType::integer)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("0")
        .min("0")
        .configTarget(&Config::tuneIterationLimit),
    param()
        .longName("core-loop-codelength-threshold")
        .description("Require at least this codelength improvement to accept a new solution in a core loop.")
        .argument(ArgType::number)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("1e-10")
        .min("0")
        .configTarget(&Config::minimumCodelengthImprovement),
    param()
        .longName("tune-iteration-relative-threshold")
        .description("Require each tune iteration to improve codelength by this fraction of the initial two-level codelength.")
        .argument(ArgType::number)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("1e-05")
        .min("0")
        .configTarget(&Config::minimumRelativeTuneIterationImprovement),
    param()
        .shortName('F')
        .longName("fast-hierarchical-solution")
        .description("Find top modules quickly. Use -FF to keep all fast levels. Use -FFF to skip recursive refinement.")
        .group(OptionGroup::Accuracy)
        .advanced()
        .incremental()
        .defaultValue("false")
        .renderPolicy("repeated_short")
        .incrementalTarget(&Config::fastHierarchicalSolution),
    param()
        .shortName('C')
        .longName("columnar")
        .description("Experimental: use the columnar search, which builds the hierarchy from small groups of nodes and up and then tunes all its levels, instead of dividing the network recursively. Works with every objective except --bipartite-map-equation, and with --two-level, and writes the same kinds of output files. It has two searches: a fast one for the standard map equation, and the classic one for everything else, see --columnar-classic.")
        .group(OptionGroup::Accuracy)
        .advanced()
        .configTarget(&Config::columnarSearch),
    param()
        .longName("columnar-classic")
        .description("Use the classic one of the two columnar searches also where the fast one could be used. It takes more time and memory on most large networks, and the codelength can be longer or shorter. A columnar run always uses it with an initial partition and with --non-redundant, --meta-data, --entropy-corrected, --preferred-number-of-modules, --recorded-teleportation, --regularized, --inner-parallelization, --prefer-modular-solution, --fast-hierarchical-solution, --tune-iteration-limit (0 = until convergence) and --tune-iteration-relative-threshold. Implies --columnar.")
        .group(OptionGroup::Accuracy)
        .advanced()
        .configTarget(&Config::columnarClassic),
    param()
        .longName("non-redundant")
        .description("Use the non-redundant code: a module's exit codebook excludes the module just left (no impossible immediate re-entry) and the first visit after entering uses a separate enter codebook (no impossible immediate exit). Scored by what that code costs on the walk, the generative map equation: the sum of its codebooks' cross-entropies against the flow they carry, which is an exact codelength, an exact negative log-likelihood, and a function of the flow model. Runs on the non-recursive columnar engine (implies --columnar). Supports undirected and directed flow, recorded teleportation, and the composable objectives (metadata, memory/state, multilayer, entropy bias, preferred number of modules), since the non-redundant code restricts which walk steps are possible, independently of which codebook a step is coded in. Cannot be combined with the lossy (rate-distortion) objective, whose noise credit is derived against the standard map equation.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::nonRedundant),
    param()
        .longName("inner-parallelization")
        .description("Experimental: use several threads for the node moves inside a trial. May produce a different partition than serial optimization. With --columnar it applies to every option and type of network, and the partition does not depend on the number of threads. Without --columnar it only batches the moves of the coarse optimization, and gains are workload-dependent and often require a relaxed core-loop-codelength-threshold and low tune-iteration-limit.")
        .group(OptionGroup::Accuracy)
        .advanced()
        .configTarget(&Config::innerParallelization),
    param()
        .longName("parallel-trials")
        .description("Run independent trials in parallel with OpenMP. --num-trials remains the total number of trials; the number of parallel workers follows the OpenMP thread count (e.g. OMP_NUM_THREADS), clamped to --num-trials. Peak memory scales with the worker count. A worker runs its trial on one thread; --inner-parallelization then keeps its search with --columnar and is ignored without it.")
        .group(OptionGroup::Accuracy)
        .advanced()
        .configTarget(&Config::parallelTrials),
    param()
        .longName("converge")
        .description("Treat the trial count as a cap and stop early once the best codelength has plateaued (no meaningful improvement over several consecutive trials). Runs trials serially; cannot be combined with parallel trials or distributed sharding. With no explicit trial count, a default cap is used.")
        .group(OptionGroup::Accuracy)
        .configTarget(&Config::convergeTrials),
    param()
        .longName("num-threads")
        .description("Effective thread budget: 'auto' (resolve from --num-threads > INFOMAP_NUM_THREADS > SLURM_CPUS_PER_TASK > OMP_NUM_THREADS > cpuset > hardware), or a positive integer. 1 forces fully serial. Governs the recursive partition, parallel trials, and inner parallelization.")
        .argument(ArgType::string)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("auto")
        .configTarget(&Config::numThreadsArg),
    param()
        .longName("threads")
        .description("Alias for --num-threads.")
        .argument(ArgType::string)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("auto")
        .configTarget(&Config::numThreadsArg),
    param()
        .longName("trial-offset")
        .description("Global index of the first trial this process runs; trial i uses seed = base_seed + (trial_offset + i). Default 0 (single-process behavior).")
        .argument(ArgType::integer)
        .group(OptionGroup::Output)
        .advanced()
        .defaultValue("0")
        .min("0")
        .configTarget(&Config::trialOffset),
    param()
        .longName("trial-results")
        .description("Write this shard's per-trial results (codelengths, seeds, best-tree reference, fingerprints) as JSON to this path, for deterministic merging of distributed shard runs into a final solution.")
        .argument(ArgType::path)
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::trialResultsPath),
    param()
        .longName("no-final-output")
        .description("Skip writing this process's aggregate best result. Per-trial outputs and --trial-results are still written.")
        .group(OptionGroup::Output)
        .advanced()
        .configTarget(&Config::noFinalOutput),
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    param()
        .longName("lossy")
        .description("Use the lossy map equation: modules whose naming overhead exceeds lambda times their entropy rate become noise modules with one shared visit codeword. Implies --two-level. Requires undirected flow.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::lossy),
    param()
        .longName("lambda")
        .description("With --lossy, the distortion price: one bit of forgone dynamics costs lambda transmitted bits. Low values lump more structure into noise modules; high values approach the standard map equation.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::lossyLambda),
#endif
#if INFOMAP_FEATURE_METADATA_ENCODING
    param()
        .longName("meta-data-encoding")
        .description("With --meta-data, code each step of the random walk with a probability set by the metadata classes of the node where the walker last restarted and the node it arrives at, instead of encoding the metadata. Implies --two-level. Requires undirected flow. Searched with the two-level search of the columnar engine.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::metaDataEncoding),
    param()
        .longName("meta-data-encoding-prob")
        .description("With --meta-data-encoding, the probability to code a step that arrives in the class where the walker restarted.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("1")
        .min("0")
        .configTarget(&Config::metaDataEncodingProb),
    param()
        .longName("meta-data-encoding-ratio")
        .description("With --meta-data-encoding, how many times less likely a step is coded when it arrives in another class. 1 codes every class alike.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("2")
        .min("1")
        .configTarget(&Config::metaDataEncodingRatio),
    param()
        .longName("meta-data-encoding-tolerance")
        .description("With --meta-data-encoding, keep the coded flow from a node to single nodes or groups of nodes where spreading it by flow would be off by at least this share of the node's walkers. Lower values store more flows per node and come closer to the exact codelength.")
        .argument(ArgType::number)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("0.001")
        .min("0")
        .configTarget(&Config::metaDataEncodingTolerance),
    param()
        .longName("meta-data-encoding-exact-limit")
        .description("With --meta-data-encoding, the largest network in nodes that gets its coded flow into each group of nodes from an exact solve, which takes time that grows faster than the square of the network size. Larger networks get it from sweeps over the links, which take time in proportion to the network size and leave out flows below the tolerance.")
        .argument(ArgType::integer)
        .group(OptionGroup::Algorithm)
        .advanced()
        .defaultValue("10000")
        .min("0")
        .configTarget(&Config::metaDataEncodingExactLimit),
    param()
        .longName("meta-data-encoding-single-start")
        .description("With --meta-data-encoding, search from single nodes only. The default also starts the first trial from two partitions built from the metadata: each class within each module of the network as it is without the metadata, and those modules.")
        .group(OptionGroup::Algorithm)
        .advanced()
        .configTarget(&Config::metaDataEncodingSingleStart),
#endif
#if INFOMAP_FEATURE_TEST_FEATURE
    param()
        .longName("test-feature")
        .description("Enable the internal feature flag canary.")
        .group(OptionGroup::Accuracy)
        .advanced()
        .configTarget(&Config::testFeature),
#endif
    param()
        .longName("prefer-modular-solution")
        .description("Prefer a modular solution even when one module gives a lower codelength.")
        .group(OptionGroup::Accuracy)
        .advanced()
        .configTarget(&Config::preferModularSolution),
    param()
        .longName("num-random-moves")
        .description("Try this many random moves in each core loop to merge weakly connected nodes.")
        .argument(ArgType::integer)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("5")
        .min("0")
        .configTarget(&Config::numRandomMoves),
    param()
        .longName("max-degree-for-random-moves")
        .description("Try random moves only for nodes with degree at most this value.")
        .argument(ArgType::integer)
        .group(OptionGroup::Accuracy)
        .advanced()
        .defaultValue("2")
        .min("0")
        .configTarget(&Config::maxDegreeForRandomMoves),
    param()
        .longName("out_directory")
        .description("Directory where output files are written, named after the network file. For results a program can read, add -o json (writes [out_directory]/[name].json) and --silent --summary-json - (prints a run summary as JSON on stdout).")
        .group(OptionGroup::Output)
        .hideFromJson()
        .listArgumentTarget(&ParsedParameterSet::optionalOutputDir),
    param()
        .shortName('v')
        .longName("verbose")
        .description("Increase console verbosity. Add more v flags to increase verbosity up to -vvv.")
        .group(OptionGroup::Output)
        .incremental()
        .defaultValue("false")
        .renderPolicy("repeated_short")
        .incrementalTarget(&Config::verbosity),
    param()
        .longName("silent")
        .description("Suppress console output.")
        .group(OptionGroup::Output)
        .configTarget(&Config::silent),
    param()
        .longName("pretty")
        .description("Deprecated no-op: pretty console output is always on. Kept for backward compatibility.")
        .group(OptionGroup::Output)
        .hidden()
        .configTarget(&Config::prettyOutput),
  };
  return parameters;
}

void registerCatalogWithProgramInterface(ProgramInterface& api, ConfigParameterTargets targets, bool isCli)
{
  for (const auto& parameter : parameterCatalog()) {
    if (!parameter.registrar) {
      continue;
    }
    if (isCli && parameter.libraryOnly) {
      continue;
    }
    if (!isCli && parameter.cliOnly) {
      continue;
    }
    parameter.registrar(api, targets, parameter);
  }
}

std::string parameterCatalogJson()
{
  Json json;
  Json parameters = Json::array();
  for (const auto& parameter : parameterCatalog()) {
    if (parameter.hidden || !parameter.includeInJson) {
      continue;
    }
    Json item;
    item["long"] = "--" + parameter.longName;
    item["short"] = parameter.shortName == '\0' ? "" : std::string("-") + parameter.shortName;
    item["description"] = parameter.description;
    item["group"] = optionGroupName(parameter.group);
    item["required"] = parameter.requireArgument;
    item["advanced"] = parameter.isAdvanced;
    item["incremental"] = parameter.incrementalArgument;
    if (parameter.requireArgument) {
      item["longType"] = argTypeName(parameter.argumentType);
      item["shortType"] = std::string(1, argTypeLetter(parameter.argumentType));
      item["default"] = parameter.defaultValue;
    } else {
      item["default"] = false;
    }
    if (!parameter.choices.empty()) {
      item["choices"] = parameter.choices;
    }
    if (!parameter.minValue.empty()) {
      item["min"] = parameter.minValue;
    }
    if (!parameter.maxValue.empty()) {
      item["max"] = parameter.maxValue;
    }
    if (!parameter.renderPolicy.empty()) {
      item["renderPolicy"] = parameter.renderPolicy;
    }
    parameters.push_back(std::move(item));
  }
  json["parameters"] = std::move(parameters);
  return json.dump(2);
}

} // namespace infomap
