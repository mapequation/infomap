/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef CONFIG_H_
#define CONFIG_H_

#include "ParsedOption.h"
#include "../utils/Date.h"
#include "../version.h"

#include <stdexcept>
#include <iomanip>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>
#include <limits>

namespace infomap {

struct FlowModel {
  static constexpr int undirected = 0;
  static constexpr int directed = 1;
  static constexpr int undirdir = 2;
  static constexpr int outdirdir = 3;
  static constexpr int rawdir = 4;
  static constexpr int precomputed = 5;

  int value = 0;

  FlowModel(int val) : value(val) {}
  FlowModel& operator=(int val)
  {
    value = val;
    return *this;
  }

  operator int&() { return value; }
  operator int() const { return value; }
};

std::ostream& operator<<(std::ostream& out, FlowModel f);
const std::vector<std::string>& flowModelNames();
bool parseFlowModel(const std::string& name, FlowModel& flowModel);
const char* flowModelToString(const FlowModel& flowModel);

// Mutable runtime state after parameter parsing and default adaptation. Add or
// change parameter metadata in ParameterCatalog, not by editing this struct alone.
struct Config {
  // Input
  bool isCLI = false;
  std::string networkFile;
  std::vector<std::string> additionalInput;
  bool stateInput = false;
  bool stateOutput = false;
  bool multilayerInput = false;
  bool regularizesMemory = false; // The prior of --regularized follows what the states remember. Set for the network of a run.
  double weightThreshold = 0.0;
  bool bipartite = false;
  bool skipAdjustBipartiteFlow = false;
  bool bipartiteTeleportation = false;
  bool bipartiteMapEquation = false;
  // How often the bipartite map equation mistakes the side of a node. At 0.5 it knows nothing of
  // the sides, as the standard map equation.
  double nodeTypeFlippingRate = 0.0;
  bool noSelfLinks = false; // Replaces includeSelfLinks
  unsigned int nodeLimit = 0;
  unsigned int matchableMultilayerIds = 0;
  std::string clusterDataFile;
  std::string metaDataFile;
  double metaDataRate = 1.0;
  bool unweightedMetaData = false;
  unsigned int numMetaDataDimensions = 0;
  // Keep the nodes of each module in the initial partition together: the search moves such a hard
  // module as one node, so it can merge hard modules but never split one. In the tree it returns,
  //  - a hard module directly under the root stays a module, and a deeper one is dissolved into the
  //    module that holds it, which its nodes then sit directly under;
  //  - a node the partition leaves out is a hard module of its own and moves freely, but one placed
  //    by assignToNeighbouringModule is locked into that neighbour's hard module.
  bool clusterDataIsHard = false;
  bool assignToNeighbouringModule = false;
  bool noInfomap = false;

  FlowModel flowModel = FlowModel::undirected;
  bool flowModelIsSet = false;
  bool directed = false;
  bool useNodeWeightsAsFlow = false;
  bool teleportToNodes = false;
  double markovTime = 1.0;
  bool variableMarkovTime = false;
  double variableMarkovTimeDamping = 1.0; // 0 for linear scaling, 1 for log scaled.
  double variableMarkovTimeMinLocalScale = 1; // Correspond to two links in undirected unweighted networks. Avoids division by zero.
  bool markovTimeNoSelfLinks = false;
  double multilayerRelaxRate = 0.15;
  int multilayerRelaxLimit = -1; // Amount of layers allowed to jump up or down
  int multilayerRelaxLimitUp = -1; // One-sided limit to higher layers
  int multilayerRelaxLimitDown = -1; // One-sided limit to lower layers
  double multilayerJSRelaxRate = 0.15;
  bool multilayerRelaxByJensenShannonDivergence = false;
  int multilayerJSRelaxLimit = -1;
  bool multilayerRelaxToSelf = false; // Couple only physical nodes across layers instead of spreading to neighbours
  bool multilayerLayerwiseStart = false; // Start the search within each layer, then go on across the layers
  unsigned int maxFlowIterations = 0; // 0: no cap, iterate until converged or no longer falling
  unsigned int minFlowIterations = 50;
  double flowTolerance = 1.0e-15; // Convergence tolerance for flow calculation (PageRank)

  // Clustering
  bool twoLevel = false;
  bool noCoarseTune = false;
  bool recordedTeleportation = false;
  bool regularized = false; // Add a Bayesian prior network with recorded teleportation (sets recordedTeleportation and teleportToNodes to true)
  double regularizationStrength = 1.0; // Scale Bayesian prior constant ln(N)/N with this factor
  bool multilayerSkipAbsentNodes = false; // Treat absence from a layer as real, so the Bayesian prior of --regularized spans only the physical nodes each layer actually holds
  double intraRegularizationStrength = 1.0; // Scale the intra-layer part of the multilayer prior, relative to regularizationStrength
  double interRegularizationStrength = 1.0; // Scale the inter-layer part of the multilayer prior, relative to regularizationStrength
  double teleportationProbability = 0.15;
  unsigned int preferredNumberOfModules = 0;
  unsigned int preferredNumberOfLevels = 0; // 0 = off. Soft, asymmetric depth preference
  double preferredNumberOfLevelsStrength = 1.0; // Scale the depth preference; 0 disables it
  bool entropyBiasCorrection = false;
  double entropyBiasCorrectionMultiplier = 1;
  unsigned long seedToRandomNumberGenerator = 123;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  bool lossy = false; // Lossy map equation: noise modules share one visit codeword
  double lossyLambda = 1.0; // Price of one bit of forgone dynamics, in transmitted bits
#endif
#if INFOMAP_FEATURE_METADATA_ENCODING
  bool metaDataEncoding = false; // Code a step with a probability set by the classes of its start and end node
  double metaDataEncodingProb = 1.0; // p: probability to code a step that ends in the class it started in
  double metaDataEncodingRatio = 2.0; // c: a step that ends in another class is coded with probability p / c
  double metaDataEncodingTolerance = 1e-3; // Flow to nodes or groups of nodes is kept where spreading it is off by this share of a node's walkers
  unsigned int metaDataEncodingExactLimit = 10000; // Largest network, in nodes, that gets exact cell flows. Larger ones get them from sweeps over the links.
  bool metaDataEncodingSingleStart = false; // Search from single nodes only, without the starts from partitions made of the meta data
#endif

  // Performance and accuracy
  unsigned int numTrials = 1;
  // --converge: run up to numTrials trials but stop once the best codelength
  // has plateaued. The stop parameters below are calibration constants, not
  // user-facing flags. Calibrated on an LFR suite spanning
  // n=300..3000 and mixing mu=0.1..0.7: these values keep worst-case codelength
  // regret vs a fixed N=200 run under ~0.05% while running a median of ~6 trials
  // (<=14 worst case). Trials-to-plateau did not grow with network size, so the
  // bounds are flat rather than size-adaptive; tolerance was insensitive across
  // 1e-8..1e-4.
  bool convergeTrials = false;
  // Internal calibration constants, not user-tunable: --converge is the only knob
  static constexpr double convergeTolerance = 1e-6; // relative best-codelength improvement that counts
  static constexpr unsigned int convergePatience = 5; // consecutive non-improving trials before stopping
  static constexpr unsigned int convergeMinTrials = 5; // floor before the plateau rule can fire
  static constexpr unsigned int convergeDefaultMaxTrials = 50; // cap used when --converge is set without an explicit -N (~3.5x headroom over worst observed)
  // Largest --matchable-multilayer-ids value whose state id still fits 32 bits: the
  // id is `physId << (ceil(log2(N)) + 1) | layerId`, so N above 2^30 makes the shift
  // count 32 or more, which is undefined behaviour. Shared with StateNetwork, which
  // reports the same bound when it rejects the shift.
  static constexpr unsigned int maxMatchableMultilayerIds = 1u << 30;
  double minimumCodelengthImprovement = 1e-10;
  double minimumSingleNodeCodelengthImprovement = 1e-16;
  bool randomizeCoreLoopLimit = false;
  unsigned int coreLoopLimit = 10;
  unsigned int levelAggregationLimit = 0;
  unsigned int tuneIterationLimit = 0; // Iterations of fine-tune/coarse-tune in two-level partition
  double minimumRelativeTuneIterationImprovement = 1e-5;
  bool onlySuperModules = false;
  unsigned int fastHierarchicalSolution = 0;
  // Use the columnar engine (--columnar), which builds the hierarchy from fine building blocks and
  // up, and tunes it as a whole, instead of dividing the network recursively
  bool columnarSearch = false;
  // The non-redundant code on the columnar engine: the exit codebook of a module
  // excludes the module just left (no impossible immediate re-entry) and the first
  // visit after entering uses a separate enter codebook (no impossible immediate
  // exit). Only the columnar engine has it, so it implies --columnar. Composes with every objective
  // correction and with higher-order input: the code restricts which walk steps are
  // possible, not which codebook a step is coded in.
  bool nonRedundant = false;
  bool preferModularSolution = false;
  bool innerParallelization = false;
  bool parallelTrials = false;
#if INFOMAP_FEATURE_TEST_FEATURE
  bool testFeature = false;
#endif
  unsigned int numRandomMoves = 5; // Amount of random moves to try in core loop, used if regularized/recorded teleportation.
  unsigned int maxDegreeForRandomMoves = 2; // Only try random moves for nodes with degree less than or equal to this value.

  // Output
  std::string outDirectory;
  std::string outName;
  std::string outputFormats;
  bool printTree = false;
  bool printFlowTree = false;
  bool printNewick = false;
  bool printJson = false;
  bool printCsv = false;
  bool printClu = false;
  bool printAllTrials = false;
  bool noOverwriteOutput = false;
  bool printConfigFingerprint = false;
  std::string timingJsonPath;
  std::string summaryJsonPath;
  std::string runManifestPath;
  bool memoryReport = false;
  std::string numThreadsArg = "auto"; // raw --num-threads / --threads argument
  unsigned int numThreads = 0; // 0 = auto; positive = explicit request
  unsigned int trialOffset = 0; // global index of this shard's first trial
  std::string trialResultsPath; // --trial-results <file.json>
  bool noFinalOutput = false; // suppress aggregate final write (per-trial still written)
  int cluLevel = 1; // Write modules at specified depth from root. 1, 2, ... or -1 for bottom level
  bool printFlowNetwork = false;
  bool printPajekNetwork = false;
  bool printStateNetwork = false;
  bool noFileOutput = false;
  unsigned int verbosity = 0;
  unsigned int verboseNumberPrecision = 9;
  bool silent = false;
  // Pretty (structured) console output is the only console rendering and is
  // always on; -v/-vv add diagnostics on top. --pretty/--no-pretty are
  // deprecated no-ops kept for backward compatibility (see ParameterCatalog).
  bool prettyOutput = true;
  bool hideBipartiteNodes = false;

  // Other
  Date startDate;
  std::string version = INFOMAP_VERSION;
  std::string parsedString;
  std::vector<ParsedOption> parsedOptions;

  Config() = default;

  explicit Config(const std::string& flags, bool isCLI = false);

  // The settings for a search in a part of the tree. They are those of the whole search, also
  // the ones added in the future, except for what the two functions change.
  Config forSubInfomap() const; // for the nodes of one module
  Config forSuperInfomap() const; // for the top modules, to find modules above them

  void adaptDefaults();

  void setStateInput() { stateInput = true; }

  void setStateOutput() { stateOutput = true; }

  void setMultilayerInput() { multilayerInput = true; }

  void setFlowModel(FlowModel value)
  {
    flowModel = value;
    flowModelIsSet = true;
  }

  bool isUndirectedClustering() const { return flowModel == FlowModel::undirected; }

  bool isUndirectedFlow() const { return flowModel == FlowModel::undirected || flowModel == FlowModel::undirdir; }

  bool printAsUndirected() const { return isUndirectedClustering(); }

  bool isMultilayerNetwork() const { return multilayerInput || !additionalInput.empty(); }
  bool isBipartite() const { return bipartite; }
  // The option is for bipartite input, which is known once the flow is calculated
  bool usesBipartiteMapEquation() const { return bipartite && bipartiteMapEquation; }

  // Whether the flow step adds the regularized prior. It is implemented for the directed and
  // undirected models; undirdir, outdirdir, rawdir and precomputed compute their flow as without
  // it. On multilayer input the prior still sets the links between layers there. Ask only once the
  // network is generated, as that settles the flow model of multilayer input.
  bool usesRegularizedFlow() const { return regularized && (flowModel == FlowModel::directed || flowModel == FlowModel::undirected); }

  bool isRegularizedMultilayerFlow() const { return isMultilayerNetwork() && usesRegularizedFlow(); }
  bool isRegularizedMemoryFlow() const { return regularizesMemory; }
  // Whether where the teleportation of a node lands depends on the node
  bool teleportsInGroups() const { return isRegularizedMultilayerFlow() || isRegularizedMemoryFlow(); }

  // Whether the coded walk has teleportation steps to record. Only the directed model and the
  // regularized prior teleport; under the other flow models the link flow already sums to 1, and
  // the recorded-teleportation terms would add exit flow with no enter flow to match.
  bool recordsTeleportation() const { return recordedTeleportation && (flowModel == FlowModel::directed || usesRegularizedFlow()); }

  // Whether the caller passed the option among the flags, as opposed to it holding its default.
  // A library caller that sets the fields directly passes no flags, so nothing counts as given.
  // Throws if there is no option of that name.
  bool isOptionGiven(const std::string& longName) const;

  bool haveMemory() const { return stateInput; }
  bool printStates() const { return stateOutput; }

  bool haveMetaData() const { return !metaDataFile.empty() || numMetaDataDimensions != 0; }

  bool haveOutput() const { return !noFileOutput; }

  bool overwriteOutput() const { return !noOverwriteOutput; }

  bool haveModularResultOutput() const
  {
    return printTree || printFlowTree || printNewick || printJson || printCsv || printClu;
  }
};

} // namespace infomap

#endif // CONFIG_H_
