/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_H_
#define INFOMAP_H_

#include "run/ResultTables.h"
#include "network/NetworkColumns.h"
#include "core/InfoNode.h"
#include "core/iterators/InfomapIterator.h"
#include "config/Config.h"
#include "output/NetworkOutput.h"
#include "output/Output.h"
#include "output/PartitionResult.h"
#include "output/RunRecord.h"
#include "flow/NetworkFlow.h"
#include "network/InitialPartition.h"
#include "network/Network.h"
#include "search/PartitionSearch.h"
#include "search/RunControl.h"
#include "utils/Date.h"
#include "utils/Log.h"
#include "utils/Stopwatch.h"

#include <cstddef>
#include <map>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

/**
 * Infomap for one network: the network, the settings, and the partition of the last run.
 *
 * A run is a RunSession, which calculates the flow and searches for the partition a number of
 * times. The search and the tree of the partition are in a PartitionSearch, so most of the
 * functions here pass a question on to that.
 *
 * Python and R have it as their engine, and build the network with the functions of Network and
 * those in network/NetworkColumns.h.
 */
class Infomap {
public:
  Infomap() : Infomap(Config()) {}

  explicit Infomap(const Config& conf) : Infomap(conf, std::make_unique<Network>(conf)) {}

  explicit Infomap(const std::string& flags, bool isCli = false) : Infomap(Config(flags, isCli)) { setInitialParameters(flags); }

  // Runs with these flags on a network that the caller made, and that has to outlive this
  Infomap(const std::string& flags, Network& network) : m_search(Config(flags, false), m_runControl), m_network(network) { setInitialParameters(flags); }

  virtual ~Infomap() = default;

  // ===================================================
  // Settings and random numbers
  // ===================================================

  Config& getConfig() noexcept { return m_search.getConfig(); }
  const Config& getConfig() const noexcept { return m_search.getConfig(); }

  Infomap& setConfig(const Config& conf)
  {
    m_search.setConfig(conf);
    Log::precision(conf.verboseNumberPrecision);
    return *this;
  }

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
  Infomap& setRandomEngine(Engine engine)
  {
    m_search.setRandomEngine(std::move(engine));
    return *this;
  }

  Infomap& reseed(unsigned int seed)
  {
    m_search.reseed(seed);
    return *this;
  }

  Infomap& setNumTrials(unsigned int N)
  {
    getConfig().numTrials = N;
    return *this;
  }

  Infomap& setVerbosity(unsigned int level)
  {
    getConfig().verbosity = level;
    return *this;
  }

  Infomap& setTwoLevel(bool value)
  {
    getConfig().twoLevel = value;
    return *this;
  }

  Infomap& setTuneIterationLimit(unsigned int value)
  {
    getConfig().tuneIterationLimit = value;
    return *this;
  }

  Infomap& setFastHierarchicalSolution(unsigned int level)
  {
    getConfig().fastHierarchicalSolution = level;
    return *this;
  }

  Infomap& setOnlySuperModules(bool value)
  {
    getConfig().onlySuperModules = value;
    return *this;
  }

  Infomap& setNoCoarseTune(bool value)
  {
    getConfig().noCoarseTune = value;
    return *this;
  }

  Infomap& setNoInfomap(bool value = true)
  {
    getConfig().noInfomap = value;
    return *this;
  }

  Infomap& setMarkovTime(double codeRate)
  {
    getConfig().markovTime = codeRate;
    return *this;
  }

  Infomap& setDirected(bool value)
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
  // The network
  // ===================================================

  void readInputData(std::string filename = "", bool accumulate = true) { m_network.readInputData(std::move(filename), accumulate); }

  bool removeLink(unsigned int sourceId, unsigned int targetId) { return m_network.removeLink(sourceId, targetId); }

  void addMetaData(unsigned int nodeId, int meta) { m_network.addMetaData(nodeId, meta); }

  void addNode(unsigned int id) { m_network.addNode(id); }
  void addNode(unsigned int id, std::string name) { m_network.addNode(id, std::move(name)); }
  void addNode(unsigned int id, double weight) { m_network.addNode(id, weight); }
  void addNode(unsigned int id, std::string name, double weight) { m_network.addNode(id, std::move(name), weight); }

  void addName(unsigned int id, const std::string& name) { m_network.addName(id, name); }
  void addPhysicalNode(unsigned int id, const std::string& name = "") { m_network.addPhysicalNode(id, name); }
  void addStateNode(unsigned int id, unsigned int physId) { m_network.addStateNode(id, physId); }
  void addStateNode(unsigned int id, unsigned int physId, std::string name) { m_network.addStateNode(id, physId, std::move(name)); }
  void addStateNode(unsigned int id, unsigned int physId, double weight) { m_network.addStateNode(id, physId, weight); }
  void addStateNode(unsigned int id, unsigned int physId, std::string name, double weight) { m_network.addStateNode(id, physId, std::move(name), weight); }

  void addLink(unsigned int sourceId, unsigned int targetId, double weight = 1.0) { m_network.addLink(sourceId, targetId, weight); }
  void addLink(unsigned int sourceId, unsigned int targetId, unsigned long weight) { m_network.addLink(sourceId, targetId, weight); }
  void addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights) { infomap::addLinks(m_network, sourceIds, targetIds, weights); }
  void addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight = 1.0) { m_network.addMultilayerLink({ layer1, n1 }, { layer2, n2 }, weight); }
  void addMultilayerLinks(const std::vector<unsigned int>& sourceLayerIds,
                          const std::vector<unsigned int>& sourceNodeIds,
                          const std::vector<unsigned int>& targetLayerIds,
                          const std::vector<unsigned int>& targetNodeIds,
                          const std::vector<double>& weights) { infomap::addMultilayerLinks(m_network, sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights); }
  void addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight) { m_network.addMultilayerIntraLink(layer, n1, n2, weight); }
  void addMultilayerIntraLinks(const std::vector<unsigned int>& layerIds,
                               const std::vector<unsigned int>& sourceNodeIds,
                               const std::vector<unsigned int>& targetNodeIds,
                               const std::vector<double>& weights) { infomap::addMultilayerIntraLinks(m_network, layerIds, sourceNodeIds, targetNodeIds, weights); }
  void addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight) { m_network.addMultilayerInterLink({ layer1, n }, layer2, interWeight); }
  void addMultilayerInterLinks(const std::vector<unsigned int>& sourceLayerIds,
                               const std::vector<unsigned int>& nodeIds,
                               const std::vector<unsigned int>& targetLayerIds,
                               const std::vector<double>& weights) { infomap::addMultilayerInterLinks(m_network, sourceLayerIds, nodeIds, targetLayerIds, weights); }

  void setBipartiteStartId(unsigned int startId) { m_network.setBipartiteStartId(startId); }

  std::string getName(unsigned int id) const
  {
    const std::string* name = m_network.findName(id);
    return name ? *name : "";
  }

  std::map<unsigned int, std::string> getNames() const { return m_network.names(); }

  std::map<unsigned int, std::string> getStateNames() const { return stateNodeNames(m_network); }

  // Resolve a physical (layer_id, node_id) to the internally generated state id.
  // Argument order is layer-first, consistent with MultilayerNode and the
  // add_multilayer_* / setMultilayerInitialPartition APIs. The network must be
  // built first (state nodes are created on the fly). Throws std::out_of_range
  // if the combination is not present.
  unsigned int getMultilayerStateId(unsigned int layerId, unsigned int nodeId) const
  {
    if (const auto* stateId = m_network.layerNodes().find({ layerId, nodeId }))
      return *stateId;
    throw std::out_of_range("No state id for (layer " + std::to_string(layerId) + ", node " + std::to_string(nodeId) + "); build the multilayer network before requesting it");
  }

  // ===================================================
  // Iterators
  // ===================================================

  InfomapIterator iterTree(int maxClusterLevel = 1) { return InfomapIterator(m_search.tree().moduleTree(), maxClusterLevel); }

  InfomapIteratorPhysical iterTreePhysical(int maxClusterLevel = 1) { return InfomapIteratorPhysical(m_search.tree().moduleTree(), maxClusterLevel); }

  InfomapModuleIterator iterModules(int maxClusterLevel = 1) { return InfomapModuleIterator(m_search.tree().moduleTree(), maxClusterLevel); }

  InfomapLeafModuleIterator iterLeafModules(int maxClusterLevel = 1) { return InfomapLeafModuleIterator(m_search.tree().moduleTree(), maxClusterLevel); }

  InfomapLeafIterator iterLeafNodes(int maxClusterLevel = 1) { return InfomapLeafIterator(m_search.tree().moduleTree(), maxClusterLevel); }

  InfomapLeafIteratorPhysical iterLeafNodesPhysical(int maxClusterLevel = 1) { return InfomapLeafIteratorPhysical(m_search.tree().moduleTree(), maxClusterLevel); }

  InfomapIterator begin(int maxClusterLevel = 1) { return InfomapIterator(m_search.tree().moduleTree(), maxClusterLevel); }

  InfomapIterator end() const { return {}; }

  // ===================================================
  // Getters
  // ===================================================

  Network& network() { return m_network; }
  const Network& network() const { return m_network; }

  // The flow of the network in the last run. None if it has not run, or if links or nodes have been
  // added or removed since.
  const NetworkFlow& flow() const;

  InfoNode& root() { return m_search.tree().root(); }
  const InfoNode& root() const { return m_search.tree().root(); }

  unsigned int numLeafNodes() const { return m_search.tree().numLeafNodes(); }

  const std::vector<InfoNode*>& leafNodes() const { return m_search.tree().leafNodes(); }

  // The search that found the partition, and its tree
  const PartitionSearch& search() const noexcept { return m_search; }

  // What the output reads
  PartitionResult result() noexcept { return { m_search.tree(), m_network, m_run }; }

  unsigned int numTopModules() const { return m_search.tree().numTopModules(); }

  unsigned int numActiveModules() const { return m_search.numActiveModules(); }

  unsigned int numNonTrivialTopModules() const { return m_search.tree().countNonTrivialTopModules(); }

  bool haveModules() const { return m_search.tree().haveModules(); }

  bool haveNonTrivialModules() const { return numNonTrivialTopModules() > 0; }

  /**
   * Number of node levels below the root, counted over every branch, 1 if no modules.
   * Alias of maxTreeDepth. This is the depth the summary, the tree writer and the JSON
   * output report, so it is what any other report of a depth should use.
   */
  unsigned int numLevels() const { return maxTreeDepth(); }

  unsigned int maxTreeDepth() const { return m_search.tree().maxTreeDepth(); }

  double getCodelength() const { return m_search.getCodelength(); }

  double getMetaCodelength(bool unweighted = false) const
  {
    const auto& objective = m_search.tree().objective();
    return unweighted ? objective.getMetaEntropy() : objective.getMetaCodelength();
  }

  double codelength() const { return m_search.tree().getHierarchicalCodelength(); }

  const std::vector<double>& codelengths() const { return m_run.codelengths; }

  double getIndexCodelength() const { return m_search.tree().getIndexCodelengthOfTree(); }

  double getModuleCodelength() const { return codelength() - getIndexCodelength(); }

  double getHierarchicalCodelength() const { return codelength(); }

  double getOneLevelCodelength() const { return m_search.tree().getOneLevelCodelength(); }

  double getReferenceOneLevelCodelength() const { return m_search.tree().referenceOneLevelCodelength(); }

  double getRelativeCodelengthSavings() const { return m_search.tree().relativeCodelengthSavings(); }

  double getEntropyRate() { return m_search.tree().entropyRate(); }
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  double getLossyRate() const { return m_search.tree().objective().getLossyRate(); }
  double getLossyDistortion() const { return m_search.tree().objective().getLossyDistortion(); }

  // 1-based indices of the top modules that are noise modules (l_i > lambda * H_i).
  std::vector<unsigned int> noiseTopModules() const { return m_search.tree().noiseTopModules(); }
#endif
  double getMaxEntropy() { return m_search.tree().maxEntropy(); }
  double getMaxFlow() { return m_search.tree().maxFlow(); }

  const Date& getStartDate() const { return m_run.startDate; }
  const Stopwatch& getElapsedTime() const { return m_run.elapsedTime; }

  const std::vector<InfoNode*>& activeNetwork() const { return m_search.activeNetwork(); }

  std::map<unsigned int, std::vector<unsigned int>> getMultilevelModules(bool states = false);

  // ===================================================
  // Tables of the result, see ResultTables.h
  // ===================================================

  std::map<std::pair<unsigned int, unsigned int>, double> getLinks(bool flow) const { return flow ? linkFlows(m_network, this->flow()) : linkValues(m_network); }

  std::vector<LinkResult> getLinkResults() const { return linkTable(m_network, flow()); }

  std::map<unsigned int, unsigned int> getModules(int level = 1, bool states = false) { return modulesByNode(result(), level, states); }

  ResultSummary getSummary() { return resultSummary(result()); }

  double getEffectiveNumModules(int level = 1) { return effectiveNumModules(result(), level); }

  NodeData getNodeData(int level = 1, bool states = false) { return nodeTable(result(), level, states); }

  // See provenanceJson() in output/Output.h: everything a caller needs to log or
  // reproduce this run, as one JSON string the bindings parse.
  std::string provenanceJson() const { return infomap::provenanceJson(getConfig(), m_run); }

  // ===================================================
  // IO
  // ===================================================

  std::ostream& toString(std::ostream& out) const
  {
    m_search.tree().objective().print(out);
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
  Infomap& setInitialPartition(const std::vector<unsigned int>& nodeIds,
                               const std::vector<unsigned int>& moduleIds)
  {
    return setInitialPartitionRows({}, nodeIds, moduleIds);
  }

  // Initial partition for a multilayer network keyed by physical identity, given
  // as parallel (layer_id, node_id, module_id) arrays. Resolution to state ids
  // waits until the network is built (the state ids don't exist before then),
  // and a (layer_id, node_id) the network does not have is an error.
  Infomap& setMultilayerInitialPartition(const std::vector<unsigned int>& layerIds,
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

  const PartitionRows& initialPartition() const noexcept { return m_initialPartition; }

  // The nodeId -> moduleId map form, kept for C++ callers. The partition is
  // stored as PartitionRows; these convert.
  using InitialPartition [[deprecated("use PartitionRows")]] = std::map<unsigned int, unsigned int>;

  [[deprecated("use setInitialPartition(nodeIds, moduleIds)")]] Infomap& setInitialPartition(const std::map<unsigned int, unsigned int>& moduleIds)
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

  void run(const std::string& parameters = "");

  void run(Network& network);

  // ===================================================
  // Cooperative interruption
  // ===================================================

  // Polled on the owner thread during run(); return true to abort with an
  // InterruptionError. No handler = unchanged behavior.
  Infomap& setInterruptHandler(InterruptCallback callback, void* userData = nullptr)
  {
    m_runControl.setInterruptHandler(callback, userData);
    return *this;
  }

  Infomap& clearInterruptHandler()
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
  Infomap& setInitialPartitionRows(const std::vector<unsigned int>& layerIds,
                                   const std::vector<unsigned int>& nodeIds,
                                   const std::vector<unsigned int>& moduleIds);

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
  std::string writeTree(const std::string& filename = "", bool states = false) { return infomap::writeTree(result(), filename, states); }

  /**
   * Write flow tree to a .ftree file.
   * This is the same as a .tree file but appended with links aggregated
   * within modules on all levels in the tree
   * @param filename the filename for the output file. If empty, use default
   * based on output directory and input file name
   * @param states if memory network, print the state-level network without merging physical nodes within modules
   * @return the filename written to
   */
  std::string writeFlowTree(const std::string& filename = "", bool states = false) { return infomap::writeFlowTree(result(), filename, states); }

  /**
   * Write Newick tree to a .tre file.
   * @param filename the filename for the output file. If empty, use default
   * based on output directory and input file name
   * @param states if memory network, print the state-level network without merging physical nodes within modules
   * @return the filename written to
   */
  std::string writeNewickTree(const std::string& filename = "", bool states = false) { return infomap::writeNewickTree(result(), filename, states); }

  std::string writeJsonTree(const std::string& filename = "", bool states = false, bool writeLinks = false) { return infomap::writeJsonTree(result(), filename, states, writeLinks); }

  std::string writeCsvTree(const std::string& filename = "", bool states = false) { return infomap::writeCsvTree(result(), filename, states); }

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
  std::string writeClu(const std::string& filename = "", bool states = false, int moduleIndexLevel = 1) { return infomap::writeClu(result(), filename, states, moduleIndexLevel); }

  // Write the network with the settings of the run, see NetworkOutput.h
  void writeStateNetwork(const std::string& filename) const { infomap::writeStateNetwork(m_network, getConfig(), filename); }
  void writePajekNetwork(const std::string& filename, bool printFlow = false) const { infomap::writePajekNetwork(m_network, getConfig(), filename, printFlow ? &flow() : nullptr); }

private:
  Infomap(const Config& conf, std::unique_ptr<Network> network) : m_search(conf, m_runControl), m_ownNetwork(std::move(network)), m_network(*m_ownNetwork) {}

  void setInitialParameters(const std::string& flags) { m_initialParameters = m_currentParameters = flags; }
  void setRunParameters(const std::string& parameters);
  void readNetwork();

protected:
  RunControl m_runControl;
  PartitionSearch m_search;

private:
  std::unique_ptr<Network> m_ownNetwork; // Null if the caller has it

protected:
  Network& m_network;
  NetworkFlow m_flow;
  // As set: physical multilayer rows stay keyed by (layer_id, node_id) until
  // the run resolves them against the built network.
  PartitionRows m_initialPartition;

  RunRecord m_run;

  std::string m_initialParameters;
  std::string m_currentParameters;
};

std::ostream& operator<<(std::ostream& out, const Infomap& infomap);

// The names of the two classes that it was before
using InfomapBase = Infomap;
using InfomapWrapper = Infomap;

} // namespace infomap

#endif // INFOMAP_H_
