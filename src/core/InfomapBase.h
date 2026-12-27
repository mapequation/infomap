/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_BASE_H_
#define INFOMAP_BASE_H_

#include "InfoNode.h"
#include "iterators/InfomapIterator.h"
#include "../io/Config.h"
#include "../io/Output.h"
#include "../io/RunMetadata.h"
#include "../network/ClusterMap.h"
#include "../network/Network.h"
#include "../search/PartitionSearch.h"
#include "../search/RunControl.h"
#include "../utils/Date.h"
#include "../utils/Log.h"
#include "../utils/Stopwatch.h"

#include <map>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace detail {
  struct PerLevelStat;
} // namespace detail

/**
 * Infomap for one network: the network, the settings, and the partition of the last run.
 *
 * A run is a RunSession, which calculates the flow and searches for the partition a number of
 * times. The search and the tree of the partition are in a PartitionSearch, so most of the
 * functions here pass a question on to that.
 */
class InfomapBase {
public:
  InfomapBase() : InfomapBase(Config()) {}

  // No Log::precision here: --parallel-trials workers are constructed inside OpenMP
  // regions, and the precision is process-global stream state. The main instance sets
  // it when it runs.
  explicit InfomapBase(const Config& conf) : m_search(conf, m_runControl), m_network(conf) {}

  explicit InfomapBase(const std::string& flags, bool isCli = false) : InfomapBase(Config(flags, isCli))
  {
    m_initialParameters = m_currentParameters = flags;
  }

  virtual ~InfomapBase() = default;

  // ===================================================
  // Settings and random numbers
  // ===================================================

  Config& getConfig() noexcept { return m_search.getConfig(); }
  const Config& getConfig() const noexcept { return m_search.getConfig(); }

  InfomapBase& setConfig(const Config& conf)
  {
    m_search.setConfig(conf);
    Log::precision(conf.verboseNumberPrecision);
    return *this;
  }

#ifndef SWIG
  /**
   * Install a seedable RNG engine for native embedders (e.g. igraph), keeping
   * Infomap's default behaviour unchanged when unused.
   *
   * Two engine shapes are accepted, both with seed(unsigned int) (which may be
   * a no-op when the host owns seeding):
   *
   * - unsigned int randInt(unsigned int min, unsigned int max): the engine's
   *   own bounded draw is used as-is. Recommended for hosts with a bounded-draw
   *   API (e.g. igraph_rng_get_integer), whose integer mapping stays
   *   platform-stable. Takes precedence when both shapes are present.
   * - A standard UniformRandomBitGenerator: its bits are mapped with
   *   std::uniform_int_distribution, whose sequence is implementation-defined
   *   (may differ between standard libraries).
   *
   * The engine drives all draws except the opt-in inner-parallel move loop
   * (--inner-parallelization, default off), which uses per-node mt19937s
   * seeded from the config seed — a host RNG is never shared across OpenMP
   * worker threads.
   *
   * Example:
   *   im.setRandomEngine(MyEngine{});
   *   im.reseed(123);
   */
  template <typename Engine>
  InfomapBase& setRandomEngine(Engine engine)
  {
    m_search.setRandomEngine(std::move(engine));
    return *this;
  }
#endif

  InfomapBase& reseed(unsigned int seed)
  {
    m_search.reseed(seed);
    return *this;
  }

  InfomapBase& setNumTrials(unsigned int N)
  {
    getConfig().numTrials = N;
    return *this;
  }

  InfomapBase& setVerbosity(unsigned int level)
  {
    getConfig().verbosity = level;
    return *this;
  }

  InfomapBase& setTwoLevel(bool value)
  {
    getConfig().twoLevel = value;
    return *this;
  }

  InfomapBase& setTuneIterationLimit(unsigned int value)
  {
    getConfig().tuneIterationLimit = value;
    return *this;
  }

  InfomapBase& setFastHierarchicalSolution(unsigned int level)
  {
    getConfig().fastHierarchicalSolution = level;
    return *this;
  }

  InfomapBase& setOnlySuperModules(bool value)
  {
    getConfig().onlySuperModules = value;
    return *this;
  }

  InfomapBase& setNoCoarseTune(bool value)
  {
    getConfig().noCoarseTune = value;
    return *this;
  }

  InfomapBase& setNoInfomap(bool value = true)
  {
    getConfig().noInfomap = value;
    return *this;
  }

  InfomapBase& setMarkovTime(double codeRate)
  {
    getConfig().markovTime = codeRate;
    return *this;
  }

  InfomapBase& setDirected(bool value)
  {
    auto& config = getConfig();
    config.directed = value;
    if (config.directed && config.isUndirectedFlow()) {
      config.flowModel = FlowModel::directed;
    } else if (!config.directed && !config.isUndirectedFlow()) {
      config.flowModel = FlowModel::undirected;
    }
    return *this;
  }

  // ===================================================
  // Iterators
  // ===================================================

  InfomapIterator iterTree(int maxClusterLevel = 1) { return { &root(), maxClusterLevel }; }

  InfomapIteratorPhysical iterTreePhysical(int maxClusterLevel = 1) { return { &root(), maxClusterLevel }; }

  InfomapModuleIterator iterModules(int maxClusterLevel = 1) { return { &root(), maxClusterLevel }; }

  InfomapLeafModuleIterator iterLeafModules(int maxClusterLevel = 1) { return { &root(), maxClusterLevel }; }

  InfomapLeafIterator iterLeafNodes(int maxClusterLevel = 1) { return { &root(), maxClusterLevel }; }

  InfomapLeafIteratorPhysical iterLeafNodesPhysical(int maxClusterLevel = 1) { return { &root(), maxClusterLevel }; }

  InfomapIterator begin(int maxClusterLevel = 1) { return { &root(), maxClusterLevel }; }

  InfomapIterator end() const { return InfomapIterator(nullptr); }

  // ===================================================
  // Getters
  // ===================================================

  Network& network() { return m_network; }
  const Network& network() const { return m_network; }

  InfoNode& root() { return m_search.root(); }
  const InfoNode& root() const { return m_search.root(); }

  unsigned int numLeafNodes() const { return m_search.numLeafNodes(); }

  const std::vector<InfoNode*>& leafNodes() const { return m_search.leafNodes(); }

#ifndef SWIG
  // The search that found the partition, and its tree
  const PartitionSearch& search() const noexcept { return m_search; }
#endif

  unsigned int numTopModules() const { return m_search.numTopModules(); }

  unsigned int numActiveModules() const { return m_search.numActiveModules(); }

  unsigned int numNonTrivialTopModules() const { return m_search.numNonTrivialTopModules(); }

  bool haveModules() const { return m_search.haveModules(); }

  bool haveNonTrivialModules() const { return m_search.haveNonTrivialModules(); }

  /**
   * Number of node levels below the root, counted over every branch, 1 if no modules.
   * Alias of maxTreeDepth. This is the depth the summary, the tree writer and the JSON
   * output report, so it is what any other report of a depth should use.
   */
  unsigned int numLevels() const { return maxTreeDepth(); }

  unsigned int maxTreeDepth() const { return m_search.maxTreeDepth(); }

  double getCodelength() const { return m_search.getCodelength(); }

  double getMetaCodelength(bool unweighted = false) const { return m_search.objective().getMetaCodelength(unweighted); }

  double codelength() const { return m_search.getHierarchicalCodelength(); }

  const std::vector<double>& codelengths() const { return m_codelengths; }

  double getIndexCodelength() const { return m_search.getIndexCodelength(); }

  double getModuleCodelength() const { return codelength() - getIndexCodelength(); }

  double getHierarchicalCodelength() const { return codelength(); }

  double getOneLevelCodelength() const { return m_search.getOneLevelCodelength(); }

#ifndef SWIG
  // The seed the run was configured with, which is not the same as reading
  // seedToRandomNumberGenerator: the serial loop moves that field to the current
  // trial's seed (base + trialOffset + index) and only gives it back when the loop
  // ends, while keepBestTrial writes the aggregate artifact from inside the loop.
  // A header reading the live field therefore recorded the last trial's seed
  // whenever the best trial was the last one, since restoreBestTrial then performs
  // no rewrite. Falls back to the live value until a run has captured it.
  //
  // Guarded from SWIG so it is not exposed as a new binding, the same way
  // getReferenceOneLevelCodelength above is: the output writer is its only caller.
  unsigned long baseSeed() const { return m_haveBaseSeed ? m_baseSeed : getConfig().seedToRandomNumberGenerator; }

  // Identity of every result-affecting input file and of the effective config,
  // captured once when a run starts so every artifact the run writes -- the
  // .tree/.ftree/.clu headers, the JSON tree, the manifest -- carries the same
  // values (#1026). Unknown (empty hash) when the network was built in memory
  // or the file was not used. Guarded from SWIG like baseSeed(); the bindings
  // read all of it through provenanceJson().
  const InputIdentity& inputIdentity() const { return m_inputIdentity; }
  const InputIdentity& clusterDataIdentity() const { return m_clusterDataIdentity; }
  const InputIdentity& metaDataIdentity() const { return m_metaDataIdentity; }
  const std::string& runConfigFingerprint() const { return m_configFingerprint; }
#endif

#ifndef SWIG
  // One-level reference reported to the user. In lossy mode this is the lossless
  // L_1 = H(p_alpha) (a lambda-independent upper bound), not the lambda-dependent
  // corrected one-module objective that getOneLevelCodelength() holds for the optimizer.
  // Guarded from SWIG so it is not exposed as a new binding; callers below use it.
  double getReferenceOneLevelCodelength() const
  {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (getConfig().lossy)
      return m_search.objective().getOneLevelLossless();
#endif
    return getOneLevelCodelength();
  }
#endif

  double getRelativeCodelengthSavings() const
  {
    auto oneLevelCodelength = getReferenceOneLevelCodelength();
    return oneLevelCodelength < 1e-16 ? 0 : 1.0 - codelength() / oneLevelCodelength;
  }

#ifndef SWIG
  double getRelativeCodelengthSavings(double codelength) const
  {
    auto oneLevelCodelength = getReferenceOneLevelCodelength();
    return oneLevelCodelength < 1e-16 ? 0 : 1.0 - codelength / oneLevelCodelength;
  }
#endif

  double getEntropyRate() { return m_search.entropyRate(); }
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  double getLossyRate() const { return m_search.objective().getLossyRate(); }
  double getLossyDistortion() const { return m_search.objective().getLossyDistortion(); }
  double getLossyOneLevelLossless() const { return m_search.objective().getOneLevelLossless(); }
  // 1-based indices of the top modules that are noise modules (l_i > lambda * H_i).
  std::vector<unsigned int> noiseTopModules() const { return m_search.noiseTopModules(); }
#endif
  double getMaxEntropy() { return m_search.maxEntropy(); }
  double getMaxFlow() { return m_search.maxFlow(); }

  const Date& getStartDate() const { return m_startDate; }
  const Stopwatch& getElapsedTime() const { return m_elapsedTime; }

  std::vector<InfoNode*>& activeNetwork() const { return m_search.activeNetwork(); }

  std::map<unsigned int, std::vector<unsigned int>> getMultilevelModules(bool states = false);

  // ===================================================
  // IO
  // ===================================================

  std::ostream& toString(std::ostream& out) const
  {
    m_search.objective().print(out);
    return out;
  }

  // ===================================================
  // Run
  // ===================================================

  // The initial partition, as parallel arrays: node nodeIds[i] starts in module
  // moduleIds[i]. Ids are state ids on a higher-order network. Nodes not listed
  // go to a neighbouring module or to a module of their own (see
  // assignToNeighbouringModule); ids the network does not have are skipped; a
  // node listed twice gets the module of its last row, with a warning. Every
  // binding sets a partition through here, so it is validated and resolved
  // against the network in one place (resolvePartition), once per run.
  InfomapBase& setInitialPartition(const std::vector<unsigned int>& nodeIds,
                                   const std::vector<unsigned int>& moduleIds)
  {
    return setInitialPartitionRows({}, nodeIds, moduleIds);
  }

  // Initial partition for a multilayer network keyed by physical identity, given
  // as parallel (layer_id, node_id, module_id) arrays. Resolution to state ids
  // waits until the network is built (the state ids don't exist before then),
  // and a (layer_id, node_id) the network does not have is an error. (issue #616)
  InfomapBase& setMultilayerInitialPartition(const std::vector<unsigned int>& layerIds,
                                             const std::vector<unsigned int>& nodeIds,
                                             const std::vector<unsigned int>& moduleIds)
  {
    if (layerIds.size() != nodeIds.size() || layerIds.size() != moduleIds.size())
      throw std::invalid_argument("setMultilayerInitialPartition: layer/node/module arrays must have equal length");
    return setInitialPartitionRows(layerIds, nodeIds, moduleIds);
  }

  // The partition as last set: the arrays given to setInitialPartition or
  // setMultilayerInitialPartition. The layer ids are empty unless the
  // partition is multilayer.
  const std::vector<unsigned int>& getInitialPartitionNodeIds() const { return m_initialPartition.nodeIds; }
  const std::vector<unsigned int>& getInitialPartitionModuleIds() const { return m_initialPartition.moduleIds; }
  const std::vector<unsigned int>& getInitialPartitionLayerIds() const { return m_initialPartition.layerIds; }

#ifndef SWIG
  const PartitionRows& initialPartition() const noexcept { return m_initialPartition; }

  // The nodeId -> moduleId map form, kept for C++ callers. The partition is
  // stored as PartitionRows; these convert.
  using InitialPartition [[deprecated("use PartitionRows")]] = std::map<unsigned int, unsigned int>;

  [[deprecated("use setInitialPartition(nodeIds, moduleIds)")]] InfomapBase& setInitialPartition(const std::map<unsigned int, unsigned int>& moduleIds)
  {
    std::vector<unsigned int> nodeIds;
    std::vector<unsigned int> modules;
    nodeIds.reserve(moduleIds.size());
    modules.reserve(moduleIds.size());
    for (const auto& nodeModule : moduleIds) {
      nodeIds.push_back(nodeModule.first);
      modules.push_back(nodeModule.second);
    }
    return setInitialPartition(nodeIds, modules);
  }

  // Empty for a multilayer partition, as before the rows replaced the map.
  [[deprecated("use getInitialPartitionNodeIds() and getInitialPartitionModuleIds()")]] std::map<unsigned int, unsigned int> getInitialPartition() const
  {
    std::map<unsigned int, unsigned int> moduleIds;
    if (m_initialPartition.hasLayers())
      return moduleIds;
    for (std::size_t i = 0; i < m_initialPartition.size(); ++i)
      moduleIds[m_initialPartition.nodeIds[i]] = m_initialPartition.moduleIds[i];
    return moduleIds;
  }
#endif

  void run(const std::string& parameters = "");

  void run(Network& network);

  // ===================================================
  // Cooperative interruption (issue #412)
  // ===================================================

  // Polled on the owner thread during run(); return true to abort with an
  // InterruptionError. No handler = unchanged behavior.
  InfomapBase& setInterruptHandler(InterruptCallback callback, void* userData = nullptr)
  {
    m_runControl.setInterruptHandler(callback, userData);
    return *this;
  }

  InfomapBase& clearInterruptHandler()
  {
    m_runControl.setInterruptHandler(nullptr, nullptr);
    return *this;
  }

  bool hasInterruptHandler() const { return m_runControl.hasInterruptHandler(); }

  // Thread-safe push to cancel an in-progress run, observed at the next
  // checkpoint. A request made before run() is cleared at run entry (so it does
  // not pre-cancel a fresh run).
  void requestInterrupt() noexcept { m_runControl.requestInterrupt(); }

  bool interruptRequested() const noexcept { return m_runControl.isInterruptRequested(); }

private:
  class RunSession;

  InfomapBase& setInitialPartitionRows(const std::vector<unsigned int>& layerIds,
                                       const std::vector<unsigned int>& nodeIds,
                                       const std::vector<unsigned int>& moduleIds);

  // A worker of parallel trials, which stops when the run that it is a part of does
  InfomapBase(const Config& conf, RunControl& control) : m_search(conf, control), m_network(conf) { m_search.leaveInterruptHandler(); }

  /**
   * Read the categories of the nodes from a file with the following format:
   * # nodeId metaData
   * 1 1
   * 2 1
   * 3 2
   * 4 2
   * 5 3
   *
   */
  void initMetaData(const std::string& metaDataFile) { m_network.readMetaData(metaDataFile); }

  void writeResult(int trial = -1);

public:
  // ===================================================
  // Output: *
  // ===================================================

  /**
   * Write tree to a .tree file.
   * @param filename the filename for the output file. If empty, use default
   * based on output directory and input file name
   * @param states if memory network, print the state-level network without merging physical nodes within modules
   * @return the filename written to
   */
  std::string writeTree(const std::string& filename = "", bool states = false) { return infomap::writeTree(*this, m_network, filename, states); }

  /**
   * Write flow tree to a .ftree file.
   * This is the same as a .tree file but appended with links aggregated
   * within modules on all levels in the tree
   * @param filename the filename for the output file. If empty, use default
   * based on output directory and input file name
   * @param states if memory network, print the state-level network without merging physical nodes within modules
   * @return the filename written to
   */
  std::string writeFlowTree(const std::string& filename = "", bool states = false) { return infomap::writeFlowTree(*this, m_network, filename, states); }

  /**
   * Write Newick tree to a .tre file.
   * @param filename the filename for the output file. If empty, use default
   * based on output directory and input file name
   * @param states if memory network, print the state-level network without merging physical nodes within modules
   * @return the filename written to
   */
  std::string writeNewickTree(const std::string& filename = "", bool states = false) { return infomap::writeNewickTree(*this, filename, states); }

  std::string writeJsonTree(const std::string& filename = "", bool states = false, bool writeLinks = false) { return infomap::writeJsonTree(*this, m_network, filename, states, writeLinks); }

  std::string writeCsvTree(const std::string& filename = "", bool states = false) { return infomap::writeCsvTree(*this, m_network, filename, states); }

  /**
   * Write tree to a .clu file.
   * @param filename the filename for the output file. If empty, use default
   * based on output directory and input file name
   * @param states if memory network, print the state-level network without merging physical nodes within modules
   * @param moduleIndexLevel the depth from the root on which to advance module index.
   * Value 1 (default) will give the module index on the coarsest level, 2 the level below and so on.
   * Value -1 will give the module index for the lowest level, i.e. the finest modular structure.
   * @return the filename written to
   */
  std::string writeClu(const std::string& filename = "", bool states = false, int moduleIndexLevel = 1) { return infomap::writeClu(*this, m_network, filename, states, moduleIndexLevel); }

protected:
#ifndef SWIG
  RunControl m_runControl;
  PartitionSearch m_search;
#endif
  Network m_network;
  // As set: physical multilayer rows stay keyed by (layer_id, node_id) until
  // the run resolves them against the built network.
  PartitionRows m_initialPartition;

  unsigned long m_baseSeed = 0;
  bool m_haveBaseSeed = false;
  // See inputIdentity(). The wrapper's readInputData records the files it read
  // in m_readInputPaths, since the bindings never set networkFile.
  InputIdentity m_inputIdentity;
  InputIdentity m_clusterDataIdentity;
  InputIdentity m_metaDataIdentity;
  std::string m_configFingerprint;
  std::vector<std::string> m_readInputPaths;
  // Hashed when the file was read, not when the run starts: a file edited in
  // between must not be hashed in the name of a partition built from the old
  // content. Dropped by any in-memory build call (InfomapWrapper).
  InputIdentity m_inputIdentityFromRead;
  bool m_networkHasInMemoryContent = false;

  // The codelength of each trial
  std::vector<double> m_codelengths;

  Date m_startDate;
  Date m_endDate;
  Stopwatch m_elapsedTime = Stopwatch(false);
  std::string m_initialParameters;
  std::string m_currentParameters;
};

#ifndef SWIG
std::ostream& operator<<(std::ostream& out, const InfomapBase& infomap);
#endif

/**
 * Print per level statistics
 */
unsigned int printPerLevelCodelength(const InfoNode& parent, std::ostream& out);

#ifndef SWIG
unsigned int printPerLevelCodelength(const std::vector<detail::PerLevelStat>& perLevelStats, std::ostream& out);
#endif

void aggregatePerLevelCodelength(const InfoNode& parent, std::vector<detail::PerLevelStat>& perLevelStat, unsigned int level = 0);

namespace detail {

  struct PerLevelStat {
    double codelength() const { return indexLength + leafLength; }

    unsigned int numNodes() const { return numModules + numLeafNodes; }

    unsigned int numModules = 0;
    unsigned int numLeafNodes = 0;
    double indexLength = 0.0;
    double leafLength = 0.0;
  };

} // namespace detail

} // namespace infomap

#endif // INFOMAP_BASE_H_
