/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_OPTIMIZER_H_
#define INFOMAP_OPTIMIZER_H_

#include "InfomapOptimizerBase.h"
#include "InfomapBase.h"
#include "../utils/HugePages.h"
#include "../utils/LinkQueue.h"
#include "../utils/VectorMap.h"
#include "../utils/infomath.h"
#include "InfoNode.h"
#include "FlowData.h"
#include "../utils/Random.h"
#include "../utils/FaultInjection.h"
#if INFOMAP_CHECK_INVARIANTS
#include "../io/InfomapError.h"
#endif
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
#include "LossyMapEquation.h"
#endif

#include <set>
#include <utility>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <numeric>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

// Below this active network size the nodes fit in the cache, so the module and the dirty
// flag of each are read from the node itself.
constexpr unsigned int minNodesForDenseSearch = 1000;

// Below this active network size the fixed costs of a parallel move sweep
// (team fork/join, proposal buffers, serial commit pass) outweigh the work.
constexpr unsigned int minNetworkSizeForInnerParallelization = 10000;

template <typename Objective>
class InfomapOptimizer : public InfomapOptimizerBase {
  using FlowDataType = typename Objective::FlowDataType;
  using DeltaFlowDataType = typename Objective::DeltaFlowDataType;

public:
  void init(InfomapBase* infomap) override
  {
    m_infomap = infomap;
    m_objective.init(infomap->getConfig());
    m_innerParallelMoveSweep = 0;
  }

  // ===================================================
  // IO
  // ===================================================

  std::ostream& toString(std::ostream& out) const override { return out << m_objective; }

  // ===================================================
  // Getters
  // ===================================================

  double getCodelength() const override { return m_objective.getCodelength(); }

  double getIndexCodelength() const override { return m_objective.getIndexCodelength(); }

  double getModuleCodelength() const override { return m_objective.getModuleCodelength(); }

  double getMetaCodelength(bool unweighted = false) const override;

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  double getLossyRate() const override;
  double getLossyDistortion() const override;
  double getLossyOneLevelLossless() const override;
#endif

  void setNetworkProperties(const StateNetwork& network) override;

  void inheritNetworkPropertiesFrom(const InfomapOptimizerBase& parent) override;

  void setNumNetworkNodes(unsigned int numNodes) override;

  void inheritObjectiveParametersFrom(const InfomapOptimizerBase& parent) override;

  bool implementsObjectiveParameters() const override;

protected:
  unsigned int numActiveModules() const override { return static_cast<unsigned int>(m_infomap->activeNetwork().size() - m_emptyModules.size()); }

  // ===================================================
  // Run: Init: *
  // ===================================================

  // Init terms that is constant for the whole network
  void initTree() override;

  void initNetwork() override;

  void initSuperNetwork() override;

  double calcCodelength(const InfoNode& parent) const override { return m_objective.calcCodelength(parent); }

  double calcTreeCodelengthCost(unsigned int numTopModules) const override { return m_objective.calcTreeCodelengthCost(numTopModules); }

  // ===================================================
  // Run: Partition: *
  // ===================================================

  void initPartition() override;

  void releaseSearchBuffers() override;

  void setNodesToVisit(const std::vector<bool>& toVisit) override;

  std::vector<bool> nodesToVisit() const override;

  void moveActiveNodesToPredefinedModules(const std::vector<unsigned int>& modules) override;

  void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow) override;

  // The flow between a node and the module it is in, and one that it may move to, with all that
  // the objective needs to price the move and to make it
  void addDeltaFlow(InfoNode& current, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta);

  double getDeltaCodelength(InfoNode& current, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta);

  bool moveNodeToPredefinedModule(InfoNode& current, unsigned int module);

  unsigned int mergeActiveNodeGroups(const std::vector<unsigned int>& groups, const std::vector<double>* maxCodebookIncrease) override;

  void relistEmptyModules();

  unsigned int optimizeActiveNetwork() override;

  // Lossy map equation: seed a noise module from the best-ranked nodes if that lowers
  // the codelength. Returns true if a module was seeded.
  bool tryNucleateNoiseModule();

  bool shouldUseInnerParallelization() const;

  unsigned int tryMoveEachNodeIntoBestModule() override;

  // The sweep of tryMoveEachNodeIntoBestModule(), compiled for nodes that store
  // their edges and may join any module, and (Factored) with what links in factored form add,
  // which is edges made on demand and a search within the layers. The first has none of the
  // checks of the second. Dense reads the modules and dirty flags from m_dense.
  template <bool Factored, bool Dense>
  unsigned int tryMoveEachNodeIntoBestModuleFor();

  unsigned int tryMoveEachNodeIntoBestModuleInParallel() override;

  void consolidateModules(bool replaceExistingModules = true) override;

  bool restoreConsolidatedOptimizationPointIfNoImprovement(bool forceRestore = false) override;

  // The change of the codelength of a move, or infinity if it is certain to be worse than the
  // best one so far. Most moves are, by far more than the bound is off.
  double deltaCodelengthUnlessWorse(double bestDeltaCodelength, InfoNode& current, DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, DeltaFlowDataType& newModuleDelta);
  double deltaCodelengthUnlessWorse(double bound, double bestDeltaCodelength, InfoNode& current, DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, DeltaFlowDataType& newModuleDelta);

  // The delta an accepted move was chosen on must be the change it made to the objective's
  // codelength. A wrong delta steers the search without breaking any bookkeeping (#830, #904),
  // so neither the flow invariants nor a recomputed codelength can see it. Throws through
  // InfomapBase::failMoveDelta. Compiled in only with INFOMAP_CHECK_INVARIANTS, like checkInvariants.
#if INFOMAP_CHECK_INVARIANTS
  void checkMoveDelta(double predictedDelta, double codelengthBefore, const char* where) const;

  // Throws if initPartitionFrom() ends elsewhere than moving the nodes to the modules does
  void checkStartFromModules(const std::vector<FlowDataType>& expectedFlow, double expectedCodelength) const;
#endif

  // ===================================================
  // Debug: *
  // ===================================================

  void printDebug() override { m_objective.printDebug(); }

  // ===================================================
  // Protected members
  // ===================================================

  InfomapBase* m_infomap = nullptr;
  Objective m_objective;
  Objective m_consolidatedObjective;
  // Scratch space for the edges of leaf nodes that store none (InfomapBase::outEdges):
  // one pair for the node a sweep is at, one for a node moved to a given module
  // The layer of each active node and of each module, while the search stays within
  // the layers (InfomapBase::searchesWithinLayers), and empty otherwise
  std::vector<unsigned int> m_nodeLayer;
  std::vector<unsigned int> m_moduleLayer;
  InfomapBase::EdgeScratch m_outEdgeScratch;
  InfomapBase::EdgeScratch m_inEdgeScratch;
  InfomapBase::EdgeScratch m_movedOutEdgeScratch;
  InfomapBase::EdgeScratch m_movedInEdgeScratch;
  std::vector<FlowDataType> m_moduleFlowData;
  std::vector<unsigned int> m_moduleMembers;
  std::vector<unsigned int> m_emptyModules;

  // Lossy map equation: noise modules offered as move targets to every node in the
  // current sweep (empty for objectives without noise modules).
  std::vector<unsigned int> m_noiseCandidates;
  static constexpr unsigned int s_maxNoiseCandidates = 4;

  template <typename O>
  auto collectNoiseCandidates(O& objective, int)
      -> decltype(objective.collectNoiseModules(m_moduleFlowData, m_moduleMembers, m_noiseCandidates, 0u), void())
  {
    objective.collectNoiseModules(m_moduleFlowData, m_moduleMembers, m_noiseCandidates, s_maxNoiseCandidates);
  }
  template <typename O>
  void collectNoiseCandidates(O&, long) { m_noiseCandidates.clear(); }

  template <typename O>
  static auto noiseRankOf(const O& objective, const InfoNode& node, int) -> decltype(objective.noiseRank(node))
  {
    return objective.noiseRank(node);
  }
  template <typename O>
  static double noiseRankOf(const O&, const InfoNode&, long) { return -std::numeric_limits<double>::infinity(); }
  unsigned int m_innerParallelMoveSweep = 0;

  struct ParallelMoveProposal {
    bool valid = false;
    bool clearDirty = false;
    unsigned int nodeIndex = 0;
    unsigned int oldModule = 0;
    unsigned int newModule = 0;
    bool targetWasEmpty = false;
    // Deltas against the sweep-start snapshot, applicable directly at commit
    // time as long as neither module has been touched earlier in the commit.
    DeltaFlowDataType oldDelta;
    DeltaFlowDataType newDelta;
  };

  // Whether a node that others have joined stays where it is. In the first sweep over single
  // nodes, modules then grow around the nodes visited first instead of breaking up again.
  bool m_joinedNodesStay = false;

  // Scratch buffers reused across move sweeps, to avoid re-allocating them
  // per sweep (serial path) or per thread per sweep (parallel path).
  std::vector<unsigned int> m_nodeEnumeration;
  std::vector<unsigned int> m_moduleEnumeration;
  std::vector<double> m_moveBounds; // of each move in m_moduleEnumeration

  // The module index and the dirty flag of each node of a large active network, by the place
  // of the node in memory. The search reads them for every neighbour of the nodes it visits,
  // and a cache line holds one node but 16 module indices. The nodes keep their own index
  // up to date, but not their own flag.
  struct DenseNodes {
    InfoNode* first = nullptr; // Start of the memory of the nodes, null when not in use
    bool inNetworkOrder = false; // The node at position i of the network is first[i]
    std::vector<unsigned int> module;
    std::vector<std::uint8_t> dirty;
  };
  DenseNodes m_dense;

  void initDenseNodes();

  void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow, std::true_type);
  void initPartitionFrom(const std::vector<unsigned int>&, const std::vector<FlowData>&, std::false_type) {}

  // The flow of the modules that the active nodes are in, from the nodes and their links
  std::vector<FlowData> sumModuleFlow();

  // Give back the memory of the module flows once the module nodes have them. It is as large as
  // the active network was, and the most memory is in use while the modules get their edges.
  void releaseModuleFlow();

  // The place of a node in the arrays of m_dense. Only when m_dense.first is set.
  std::size_t denseIndex(const InfoNode& node) const { return static_cast<std::size_t>(&node - m_dense.first); }

  unsigned int moduleOf(const InfoNode& node) const { return m_dense.first != nullptr ? m_dense.module[denseIndex(node)] : node.index; }

  VectorMap<DeltaFlowDataType> m_deltaFlow;
  std::vector<VectorMap<DeltaFlowDataType>> m_threadDeltaFlow;
  std::vector<std::vector<unsigned int>> m_threadModuleEnumeration;
  std::vector<ParallelMoveProposal> m_moveProposals;
  std::vector<unsigned int> m_randomMoveTargets;
  std::vector<unsigned int> m_randomMoveTargetOffsets;
  std::vector<unsigned int> m_acceptedProposalIndices;
  // Per-module stamp of the last sweep whose commit phase changed the module,
  // letting later proposals in the same commit skip the recheck when both of
  // their modules are unchanged since the sweep-start snapshot.
  std::vector<unsigned int> m_moduleTouchedSweep;
};

// ===================================================
// Getters
// ===================================================

template <>
inline double InfomapOptimizer<MetaMapEquation>::getMetaCodelength(bool unweighted) const
{
  return m_objective.getMetaCodelength(unweighted);
}

template <typename Objective>
inline double InfomapOptimizer<Objective>::getMetaCodelength(bool /*unweighted*/) const
{
  return 0.0;
}

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
template <>
inline double InfomapOptimizer<LossyMapEquation>::getLossyRate() const
{
  return m_objective.getLossyRate();
}

template <>
inline double InfomapOptimizer<LossyMapEquation>::getLossyDistortion() const
{
  return m_objective.getLossyDistortion();
}

template <typename Objective>
inline double InfomapOptimizer<Objective>::getLossyRate() const
{
  return 0.0;
}

template <typename Objective>
inline double InfomapOptimizer<Objective>::getLossyDistortion() const
{
  return 0.0;
}

template <>
inline double InfomapOptimizer<LossyMapEquation>::getLossyOneLevelLossless() const
{
  return m_objective.getOneLevelLossless();
}

template <typename Objective>
inline double InfomapOptimizer<Objective>::getLossyOneLevelLossless() const
{
  return 0.0;
}
#endif

// Only BiasedMapEquation uses per-network properties; every other objective keeps the no-op.
template <typename Objective>
inline void InfomapOptimizer<Objective>::setNetworkProperties(const StateNetwork& /*network*/)
{
}

template <>
inline void InfomapOptimizer<BiasedMapEquation>::setNetworkProperties(const StateNetwork& network)
{
  m_objective.setNetworkProperties(network);
}

template <typename Objective>
inline void InfomapOptimizer<Objective>::inheritNetworkPropertiesFrom(const InfomapOptimizerBase& /*parent*/)
{
}

template <>
inline void InfomapOptimizer<BiasedMapEquation>::inheritNetworkPropertiesFrom(const InfomapOptimizerBase& parent)
{
  // The objective type is identical across a whole run, so the parent optimizer is also a
  // BiasedMapEquation optimizer. Copy the full-network properties so sub/super instances keep
  // the same entropy bias correction normalization the shared static used to provide.
  if (const auto* p = dynamic_cast<const InfomapOptimizer<BiasedMapEquation>*>(&parent))
    m_objective.setNetworkPropertiesFrom(p->m_objective);
}

template <typename Objective>
inline void InfomapOptimizer<Objective>::setNumNetworkNodes(unsigned int /*numNodes*/)
{
}

template <>
inline void InfomapOptimizer<BiasedMapEquation>::setNumNetworkNodes(unsigned int numNodes)
{
  m_objective.setNumNodes(numNodes);
}

template <typename Objective>
inline void InfomapOptimizer<Objective>::inheritObjectiveParametersFrom(const InfomapOptimizerBase& /*parent*/)
{
}

template <>
inline void InfomapOptimizer<BiasedMapEquation>::inheritObjectiveParametersFrom(const InfomapOptimizerBase& parent)
{
  // The super-level instance is the only one whose objective is not built from the run's own
  // Config, so it is the only one that needs this. The super objective is always this one, but the
  // parent's is not: a memory, meta-data or regularized-multilayer run has a different objective
  // at the level above, the cast then fails, and nothing is inherited. That is the status quo for
  // those runs -- only BiasedMapEquation implements the correction and the module-count preference
  // at all, which is the separate open box in #904.
  if (const auto* p = dynamic_cast<const InfomapOptimizer<BiasedMapEquation>*>(&parent))
    m_objective.setObjectiveParametersFrom(p->m_objective);
}

template <typename Objective>
inline bool InfomapOptimizer<Objective>::implementsObjectiveParameters() const
{
  return false;
}

template <>
inline bool InfomapOptimizer<BiasedMapEquation>::implementsObjectiveParameters() const
{
  return true;
}

template <>
inline bool InfomapOptimizer<MetaMapEquation>::shouldUseInnerParallelization() const
{
  // MetaMapEquation keeps metadata per module that is updated together with
  // accepted moves; keep it on the serial path for now.
  return false;
}

template <>
inline bool InfomapOptimizer<MemMapEquation>::shouldUseInnerParallelization() const
{
  // MemMapEquation keeps extra physical-node state that is updated together
  // with accepted moves. Keep it on the stable serial path until that state can
  // be batched with the module-flow updates.
  return false;
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
template <>
inline bool InfomapOptimizer<RegularizedMultilayerMapEquation>::shouldUseInnerParallelization() const
{
  // RegularizedMultilayerMapEquation extends the memory objective with layer
  // teleportation state. Keep it on the stable serial path until those updates
  // can be batched with module-flow and physical-node updates.
  return false;
}
#endif

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
template <>
inline bool InfomapOptimizer<LossyMapEquation>::shouldUseInnerParallelization() const
{
  // LossyMapEquation keeps per-module loss/entropy aggregates that are updated
  // together with accepted moves; keep it on the serial path for now.
  return false;
}
#endif

template <typename Objective>
inline bool InfomapOptimizer<Objective>::shouldUseInnerParallelization() const
{
  if (!m_infomap->innerParallelization)
    return false;
  // The parallel sweep reads the edges the nodes store
  if (m_infomap->haveVirtualLeafEdges())
    return false;
#ifdef _OPENMP
  // Inside parallel trials or the recursive-partition tasks, a nested team
  // would run with one thread but still pay the region and buffer setup,
  // so keep nested instances on the serial path.
  if (omp_in_parallel())
    return false;
  // With a single OpenMP thread the parallel sweep has the same fixed costs
  // (proposal buffers, separate commit pass) and no parallelism to pay for them.
  if (omp_get_max_threads() < 2)
    return false;
  return m_infomap->activeNetwork().size() >= minNetworkSizeForInnerParallelization;
#else
  return false;
#endif
}

// ===================================================
// Run: Init: *
// ===================================================

template <typename Objective>
inline void InfomapOptimizer<Objective>::initTree()
{
  Log(4) << "InfomapOptimizer::initTree()...\n";
  m_objective.initTree(m_infomap->root());
}

template <typename Objective>
inline void InfomapOptimizer<Objective>::initNetwork()
{
  Log(4) << "InfomapOptimizer::initNetwork()...\n";
  m_objective.initNetwork(m_infomap->root());

  if (!m_infomap->isMainInfomap())
    m_objective.initSubNetwork(m_infomap->root()); // TODO: Already called in initNetwork?
}

template <typename Objective>
inline void InfomapOptimizer<Objective>::initSuperNetwork()
{
  Log(4) << "InfomapOptimizer::initSuperNetwork()...\n";
  m_objective.initSuperNetwork(m_infomap->root());
}

// ===================================================
// Run: Partition: *
// ===================================================

template <typename Objective>
void InfomapOptimizer<Objective>::initDenseNodes()
{
  auto& network = m_infomap->activeNetwork();
  m_dense.first = nullptr;
  if (network.size() < minNodesForDenseSearch || shouldUseInnerParallelization())
    return;

  // The nodes of a level are allocated together, but the search can also start from
  // modules that were made one at a time
  const auto chunk = m_infomap->m_nodePool.chunkOf(network[0]);
  InfoNode* const first = chunk.first;
  if (first == nullptr)
    return;
  bool inNetworkOrder = true;
  for (std::size_t i = 0; i < network.size(); ++i) {
    if (network[i] < first || network[i] >= first + chunk.second)
      return;
    inNetworkOrder = inNetworkOrder && network[i] == first + i;
  }

  // The layers of the nodes are listed in network order
  if (m_infomap->searchesWithinLayers() && !inNetworkOrder)
    return;

  m_dense.first = first;
  m_dense.inNetworkOrder = inNetworkOrder;
  m_dense.module.resize(chunk.second);
  m_dense.dirty.assign(chunk.second, 1);
  for (const InfoNode* node : network)
    m_dense.module[static_cast<std::size_t>(node - first)] = node->index;
}

template <typename Objective>
void InfomapOptimizer<Objective>::initPartition()
{
  auto& network = m_infomap->activeNetwork();
  Log(4).print("InfomapOptimizer::initPartition() with {} nodes...\n", network.size());

  // Init one module for each node
  auto numNodes = network.size();
  m_moduleFlowData.reserve(numNodes);
  adviseHugePages(m_moduleFlowData.data(), numNodes * sizeof(FlowDataType));
  m_moduleFlowData.resize(numNodes);
  m_moduleMembers.assign(numNodes, 1);
  m_emptyModules.clear();
  m_emptyModules.reserve(numNodes);

  unsigned int i = 0;
  for (auto& nodePtr : network) {
    InfoNode& node = *nodePtr;
    node.index = i; // Unique module index for each node
    node.dirty = true;
    ++i;
  }

  initDenseNodes();

  m_objective.initPartition(network, m_moduleFlowData);

  // A search within the layers needs the layer of each node, which for a module is the
  // layer of all its leaf nodes, and of each module, which starts as its only node's
  m_nodeLayer.clear();
  m_moduleLayer.clear();
  if (m_infomap->searchesWithinLayers()) {
    m_nodeLayer.reserve(numNodes);
    for (const InfoNode* node : network) {
      while (node->firstChild != nullptr)
        node = node->firstChild;
      m_nodeLayer.push_back(node->layerId);
    }
    m_moduleLayer = m_nodeLayer;
  }
}

template <typename Objective>
void InfomapOptimizer<Objective>::releaseModuleFlow()
{
  // Small arrays are kept, since allocating them anew takes longer than they are worth
  constexpr std::size_t minBytesToRelease = std::size_t { 1 } << 20;
  if (m_moduleFlowData.capacity() * sizeof(FlowDataType) >= minBytesToRelease)
    m_moduleFlowData = std::vector<FlowDataType>();
}

template <typename Objective>
void InfomapOptimizer<Objective>::releaseSearchBuffers()
{
  // Assigning an empty vector frees the memory, which clear() does not
  m_moduleFlowData = std::vector<FlowDataType>();
  m_moduleMembers = std::vector<unsigned int>();
  m_emptyModules = std::vector<unsigned int>();
  m_nodeEnumeration = std::vector<unsigned int>();
  m_moduleEnumeration = std::vector<unsigned int>();
  m_dense = DenseNodes();
  m_deltaFlow = VectorMap<DeltaFlowDataType>();
  m_threadDeltaFlow = std::vector<VectorMap<DeltaFlowDataType>>();
  m_threadModuleEnumeration = std::vector<std::vector<unsigned int>>();
  m_moveProposals = std::vector<ParallelMoveProposal>();
  m_randomMoveTargets = std::vector<unsigned int>();
  m_randomMoveTargetOffsets = std::vector<unsigned int>();
  m_acceptedProposalIndices = std::vector<unsigned int>();
  m_moduleTouchedSweep = std::vector<unsigned int>();
  m_nodeLayer = std::vector<unsigned int>();
  m_moduleLayer = std::vector<unsigned int>();
  m_outEdgeScratch = InfomapBase::EdgeScratch();
  m_inEdgeScratch = InfomapBase::EdgeScratch();
  m_movedOutEdgeScratch = InfomapBase::EdgeScratch();
  m_movedInEdgeScratch = InfomapBase::EdgeScratch();
}

template <typename Objective>
void InfomapOptimizer<Objective>::setNodesToVisit(const std::vector<bool>& toVisit)
{
  const auto& network = m_infomap->activeNetwork();
  for (std::size_t i = 0; i < network.size(); ++i) {
    network[i]->dirty = toVisit[i];
    if (m_dense.first != nullptr)
      m_dense.dirty[denseIndex(*network[i])] = toVisit[i] ? 1 : 0;
  }
}

template <typename Objective>
std::vector<bool> InfomapOptimizer<Objective>::nodesToVisit() const
{
  const auto& network = m_infomap->activeNetwork();
  std::vector<bool> toVisit(network.size());
  for (std::size_t i = 0; i < network.size(); ++i)
    toVisit[i] = m_dense.first != nullptr ? m_dense.dirty[denseIndex(*network[i])] != 0 : network[i]->dirty;
  return toVisit;
}

template <typename Objective>
void InfomapOptimizer<Objective>::moveActiveNodesToPredefinedModules(const std::vector<unsigned int>& modules)
{
  auto& network = m_infomap->activeNetwork();
  auto numNodes = network.size();
  if (modules.size() != numNodes)
    throw std::length_error("Size of predefined modules differ from size of active network.");

  for (unsigned int i = 0; i < numNodes; ++i) {
    moveNodeToPredefinedModule(*network[i], modules[i]);
  }

  // A predefined move can enter any empty module, not only the last one listed
  relistEmptyModules();
}

template <typename Objective>
std::vector<FlowData> InfomapOptimizer<Objective>::sumModuleFlow()
{
  auto& network = m_infomap->activeNetwork();
  std::vector<FlowData> moduleFlow(network.size());
  for (const auto* node : network) {
    auto& module = moduleFlow[node->index];
    module.flow += node->data.flow;
    module.enterFlow += node->data.enterFlow;
    module.exitFlow += node->data.exitFlow;
    module.teleportFlow += node->data.teleportFlow;
    module.teleportWeight += node->data.teleportWeight;
  }

  // The nodes also have flow to and from nodes outside the active network, so take away what
  // goes on within the modules instead of adding up what goes between them. An undirected
  // link has half its flow in each direction at both ends.
  const bool countsTeleportation = m_objective.countsTeleportation();
  for (auto* node : network) {
    double flowWithin = 0.0;
    for (const auto& e : node->outEdges()) {
      if (moduleOf(*e.neighbour) == node->index)
        flowWithin += e.flow;
    }
    auto& module = moduleFlow[node->index];
    if (countsTeleportation)
      flowWithin += node->data.teleportFlow * (module.teleportWeight - node->data.teleportWeight);
    module.enterFlow -= flowWithin;
    module.exitFlow -= flowWithin;
  }
  return moduleFlow;
}

template <typename Objective>
void InfomapOptimizer<Objective>::initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow)
{
  // Nodes without stored links are left to the slower way
  if (Objective::StartsFromModules::value && !m_infomap->haveVirtualLeafEdges()) {
#if INFOMAP_CHECK_INVARIANTS
    initPartition();
    moveActiveNodesToPredefinedModules(modules);
    const auto expectedFlow = m_moduleFlowData;
    const double expectedCodelength = getCodelength();
#endif
    initPartitionFrom(modules, moduleFlow, typename Objective::StartsFromModules());
#if INFOMAP_CHECK_INVARIANTS
    checkStartFromModules(expectedFlow, expectedCodelength);
#endif
  } else {
    initPartition();
    moveActiveNodesToPredefinedModules(modules);
  }
}

template <typename Objective>
void InfomapOptimizer<Objective>::initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow, std::true_type)
{
  auto& network = m_infomap->activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  if (modules.size() != numNodes)
    throw std::length_error("Size of predefined modules differ from size of active network.");

  m_moduleMembers.assign(numNodes, 0);
  for (unsigned int i = 0; i < numNodes; ++i) {
    network[i]->index = modules[i];
    network[i]->dirty = true;
    ++m_moduleMembers[modules[i]];
  }
  relistEmptyModules();
  initDenseNodes();

  std::vector<FlowData> summedFlow;
  if (moduleFlow.empty())
    summedFlow = sumModuleFlow();
  m_moduleFlowData.reserve(numNodes);
  adviseHugePages(m_moduleFlowData.data(), numNodes * sizeof(FlowDataType));
  m_moduleFlowData.clear();
  for (const auto& flow : moduleFlow.empty() ? summedFlow : moduleFlow)
    m_moduleFlowData.emplace_back(flow);
  m_moduleFlowData.resize(numNodes);
  m_objective.initPartition(network, m_moduleFlowData, numActiveModules());
}

template <typename Objective>
void InfomapOptimizer<Objective>::relistEmptyModules()
{
  m_emptyModules.clear();
  for (unsigned int moduleIndex = 0; moduleIndex < m_moduleMembers.size(); ++moduleIndex) {
    if (m_moduleMembers[moduleIndex] == 0)
      m_emptyModules.push_back(moduleIndex);
  }
}

template <typename Objective>
void InfomapOptimizer<Objective>::addDeltaFlow(InfoNode& current, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta)
{
  // Kept apart from the deltas, which the compiler would read and write for every link
  const unsigned int oldModule = oldModuleDelta.module;
  const unsigned int newModule = newModuleDelta.module;
  double exitOld = 0.0, exitNew = 0.0, enterOld = 0.0, enterNew = 0.0;
  for (auto& e : m_infomap->outEdges(current, m_movedOutEdgeScratch)) {
    const unsigned int otherModule = moduleOf(*e.neighbour);
    if (otherModule == oldModule)
      exitOld += e.flow;
    else if (otherModule == newModule)
      exitNew += e.flow;
  }
  for (auto& e : m_infomap->inEdges(current, m_movedInEdgeScratch)) {
    const unsigned int otherModule = moduleOf(*e.neighbour);
    if (otherModule == oldModule)
      enterOld += e.flow;
    else if (otherModule == newModule)
      enterNew += e.flow;
  }
  oldModuleDelta.deltaExit += exitOld;
  oldModuleDelta.deltaEnter += enterOld;
  newModuleDelta.deltaExit += exitNew;
  newModuleDelta.deltaEnter += enterNew;
  m_objective.addMemoryContributions(current, oldModuleDelta, newModuleDelta);
  m_objective.addTeleportationFlow(current, m_moduleFlowData, oldModuleDelta, newModuleDelta);
}

template <typename Objective>
double InfomapOptimizer<Objective>::getDeltaCodelength(InfoNode& current, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta)
{
  const OldSideTerms oldSide = m_objective.hoistOldSide(current, oldModuleDelta, m_moduleFlowData);
  return m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
}

template <typename Objective>
bool InfomapOptimizer<Objective>::moveNodeToPredefinedModule(InfoNode& current, unsigned int newModule)
{
  unsigned int oldM = current.index;
  unsigned int newM = newModule;

  if (newM == oldM) {
    return false;
  }

  DeltaFlowDataType oldModuleDelta(oldM, 0.0, 0.0);
  DeltaFlowDataType newModuleDelta(newM, 0.0, 0.0);
  addDeltaFlow(current, oldModuleDelta, newModuleDelta);

  // Update empty module vector
  if (m_moduleMembers[newM] == 0) {
    m_emptyModules.pop_back();
  }
  if (m_moduleMembers[current.index] == 1) {
    m_emptyModules.push_back(oldM);
  }

  m_objective.updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, m_moduleFlowData, m_moduleMembers);

  m_moduleMembers[oldM] -= 1;
  m_moduleMembers[newM] += 1;

  current.index = newM;
  if (m_dense.first != nullptr)
    m_dense.module[denseIndex(current)] = newM;
  return true;
}

template <typename Objective>
unsigned int InfomapOptimizer<Objective>::mergeActiveNodeGroups(const std::vector<unsigned int>& groups, const std::vector<double>* maxCodebookIncrease)
{
  auto& network = m_infomap->activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  if (groups.size() != numNodes)
    throw std::length_error("Size of groups differ from size of active network.");

  // The nodes of each group, in network order
  std::vector<unsigned int> groupStart(numNodes + 1, 0);
  for (unsigned int group : groups)
    ++groupStart[group + 1];
  for (unsigned int i = 0; i < numNodes; ++i)
    groupStart[i + 1] += groupStart[i];
  std::vector<unsigned int> members(numNodes);
  {
    std::vector<unsigned int> fill(groupStart.begin(), groupStart.end() - 1);
    for (unsigned int i = 0; i < numNodes; ++i)
      members[fill[groups[i]]++] = i;
  }

  unsigned int numMerged = 0;
  for (unsigned int group = 0; group < numNodes; ++group) {
    const unsigned int first = groupStart[group];
    const unsigned int last = groupStart[group + 1];
    if (last - first < 2)
      continue;
    const double codelengthBefore = m_objective.getCodelength();
    const double indexCodelengthBefore = m_objective.getIndexCodelength();
    for (unsigned int k = first + 1; k < last; ++k)
      moveNodeToPredefinedModule(*network[members[k]], members[first]);
    const double deltaCodelength = m_objective.getCodelength() - codelengthBefore;
    const double deltaIndexCodelength = m_objective.getIndexCodelength() - indexCodelengthBefore;
    if (deltaCodelength < -m_infomap->minimumCodelengthImprovement
        && (maxCodebookIncrease == nullptr || deltaCodelength - deltaIndexCodelength < (*maxCodebookIncrease)[group])) {
      ++numMerged;
      continue;
    }
    // Each node started alone in the module of its own index. Undo in reverse order
    // (keeps m_emptyModules consistent).
    for (unsigned int k = last; k-- > first + 1;)
      moveNodeToPredefinedModule(*network[members[k]], members[k]);
  }
  return numMerged;
}

template <typename Objective>
INFOMAP_HOT inline unsigned int InfomapOptimizer<Objective>::optimizeActiveNetwork()
{
  unsigned int coreLoopCount = 0;
  unsigned int numEffectiveLoops = 0;
  double oldCodelength = m_objective.getCodelength();
  unsigned int loopLimit = m_infomap->coreLoopLimit;
  unsigned int minRandLoop = 2;
  if (loopLimit >= minRandLoop && m_infomap->randomizeCoreLoopLimit)
    loopLimit = m_infomap->m_rand.randInt(minRandLoop, loopLimit);
  if (m_infomap->m_aggregationLevel > 0 || m_infomap->m_isCoarseTune) {
    loopLimit = 20;
  }
  // The merges that follow move what is left over in whole modules, and tuning goes back to
  // the nodes, so sweeping on here gains less than it costs.
  const bool isFirstLoop = m_infomap->isFirstLoop() && m_infomap->tuneIterationLimit != 1;
  // State networks do not gain from it on average, and single ones get longer codes, so there
  // the joined nodes stay in every sweep.
  const bool canMoveAgain = isFirstLoop && (!m_infomap->haveMemory() || m_infomap->isMultilayerNetwork());
  if (canMoveAgain)
    loopLimit = std::min(loopLimit, 4u);

  auto runCoreLoops = [&]() {
    coreLoopCount = 0;
    oldCodelength = m_objective.getCodelength();
    do {
      // Cancellation checkpoint (#412): between the inner sweeps, so a throw here
      // never unwinds through an OpenMP region.
      m_infomap->pollInterrupt();
      ++coreLoopCount;
      m_joinedNodesStay = isFirstLoop && (coreLoopCount == 1 || !canMoveAgain);
      unsigned int numNodesMoved = shouldUseInnerParallelization()
          ? tryMoveEachNodeIntoBestModuleInParallel()
          : tryMoveEachNodeIntoBestModule();
      // Break if not enough improvement
      if (numNodesMoved == 0 || m_objective.getCodelength() >= oldCodelength - m_infomap->minimumCodelengthImprovement)
        break;
      ++numEffectiveLoops;
      oldCodelength = m_objective.getCodelength();
    } while (coreLoopCount != loopLimit);
  };

  runCoreLoops();

  // Lossy: a noise module pays off only above a critical size, so no sequence of
  // single-node moves starts one. Seed it from the best-ranked nodes, then let the
  // core loop adjust its members.
  if (tryNucleateNoiseModule()) {
    ++numEffectiveLoops;
    runCoreLoops();
  }

  return numEffectiveLoops;
}

template <typename Objective>
bool InfomapOptimizer<Objective>::tryNucleateNoiseModule()
{
  auto& network = m_infomap->activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  // Only when fine-tuning leaf nodes in the modules of a finished pass: seeding from the
  // immature partition of the first core loop can sweep the whole network into one module.
  const bool isFineTune = m_infomap->m_tuneIterationIndex > 0 && !m_infomap->m_isCoarseTune
      && m_infomap->m_aggregationLevel == 0 && numNodes == m_infomap->numLeafNodes();
  if (!isFineTune || numNodes < 3 || m_emptyModules.empty() || !m_infomap->isMainInfomap())
    return false;

  // Best candidates first; objectives without noise modules rank every node -inf
  std::vector<std::pair<double, unsigned int>> ranked;
  ranked.reserve(numNodes);
  for (unsigned int i = 0; i < numNodes; ++i) {
    const double rank = noiseRankOf(m_objective, *network[i], 0);
    if (std::isfinite(rank))
      ranked.emplace_back(-rank, i);
  }
  if (ranked.size() < 2)
    return false;
  std::sort(ranked.begin(), ranked.end());

  // Move the ranked nodes one by one into an empty module and remember the prefix
  // with the lowest codelength. The codelength first rises, since a small noise
  // module costs more in module switches than it saves in node names.
  const unsigned int seedModule = m_emptyModules.back();
  const double startCodelength = m_objective.getCodelength();
  double bestCodelength = startCodelength;
  unsigned int bestCount = 0;
  const auto numRanked = static_cast<unsigned int>(std::min<std::size_t>(ranked.size(), numNodes - 1));
  std::vector<unsigned int> oldModules(numRanked);
  for (unsigned int k = 0; k < numRanked; ++k) {
    InfoNode& node = *network[ranked[k].second];
    oldModules[k] = node.index;
    moveNodeToPredefinedModule(node, seedModule);
    if (m_objective.getCodelength() < bestCodelength - m_infomap->minimumCodelengthImprovement) {
      bestCodelength = m_objective.getCodelength();
      bestCount = k + 1;
    }
  }
  // Undo in reverse order beyond the best prefix (keeps m_emptyModules consistent)
  for (unsigned int k = numRanked; k-- > bestCount;) {
    moveNodeToPredefinedModule(*network[ranked[k].second], oldModules[k]);
  }
  Log(4).print("Noise seed: kept {} of {} ranked nodes, codelength {} -> {}\n", bestCount, numRanked, startCodelength, m_objective.getCodelength());
  if (bestCount == 0)
    return false;

  for (auto& nodePtr : network)
    nodePtr->dirty = true;
  std::fill(m_dense.dirty.begin(), m_dense.dirty.end(), std::uint8_t { 1 });
  return true;
}

template <typename Objective>
unsigned int InfomapOptimizer<Objective>::tryMoveEachNodeIntoBestModule()
{
  if (m_infomap->haveVirtualLeafEdges())
    return m_dense.first != nullptr ? tryMoveEachNodeIntoBestModuleFor<true, true>() : tryMoveEachNodeIntoBestModuleFor<true, false>();
  return m_dense.first != nullptr ? tryMoveEachNodeIntoBestModuleFor<false, true>() : tryMoveEachNodeIntoBestModuleFor<false, false>();
}

// The nodes are visited in random order, so on a large network every visit starts by waiting
// for memory. Ask for what the next visits read in three steps, as each one needs the last:
// the pointer to the node, the node, and its edges.
INFOMAP_ALWAYS_INLINE inline void prefetchVisits(const std::vector<InfoNode*>& network, const std::vector<unsigned int>& nodeEnumeration, std::size_t i)
{
  if (i + 24 >= nodeEnumeration.size())
    return;
  INFOMAP_PREFETCH(&network[nodeEnumeration[i + 24]]);
  network[nodeEnumeration[i + 12]]->prefetch();
  network[nodeEnumeration[i + 4]]->prefetchEdges();
}

template <typename Objective>
template <bool Factored, bool Dense>
INFOMAP_HOT unsigned int InfomapOptimizer<Objective>::tryMoveEachNodeIntoBestModuleFor()
{
  auto& network = m_infomap->activeNetwork();
  auto& nodeEnumeration = m_nodeEnumeration;
  InfoNode* const first = m_dense.first;
  unsigned int* const denseModule = m_dense.module.data();
  std::uint8_t* const denseDirty = m_dense.dirty.data();
  const auto moduleIndex = [=](const InfoNode& node) { return Dense ? denseModule[&node - first] : node.index; };
  const auto setDirty = [=](InfoNode& node, bool dirty) {
    if (Dense)
      denseDirty[&node - first] = dirty ? 1 : 0;
    else
      node.dirty = dirty;
  };

  collectNoiseCandidates(m_objective, 0);
  const bool hasNoiseCandidates = !m_noiseCandidates.empty();

  // Get random enumeration of the nodes to visit, by their places in memory if those are
  // known and else in the network. A noise module can become attractive to a node none of
  // whose neighbours moved.
  const auto networkSize = static_cast<unsigned int>(network.size());
  nodeEnumeration.clear();
  for (unsigned int i = 0; i < networkSize; ++i) {
    const unsigned int place = Dense && !m_dense.inNetworkOrder ? static_cast<unsigned int>(network[i] - first) : i;
    if (hasNoiseCandidates || (Dense ? denseDirty[place] != 0 : network[place]->dirty))
      nodeEnumeration.push_back(place);
  }
  m_infomap->m_rand.shuffle(nodeEnumeration);
  const auto nodeAt = [&](unsigned int i) -> InfoNode& { return Dense ? first[nodeEnumeration[i]] : *network[nodeEnumeration[i]]; };

  auto numNodes = static_cast<unsigned int>(nodeEnumeration.size());
  unsigned int numMoved = 0;
  unsigned int numRandomMoves = std::min(m_infomap->numRandomMoves, networkSize);

  // Map with module links, persistent across sweeps
  if (m_deltaFlow.capacity() < networkSize)
    m_deltaFlow = VectorMap<DeltaFlowDataType>(networkSize);
  auto& deltaFlow = m_deltaFlow;

  for (unsigned int i = 0; i < numNodes; ++i) {
    if (Dense) {
      if (i + 12 < numNodes) {
        nodeAt(i + 12).prefetch();
        nodeAt(i + 4).prefetchEdges();
      }
    } else {
      prefetchVisits(network, nodeEnumeration, i);
    }
    if (i + 12 < numNodes) {
      const auto prefetchMemory = [&](unsigned int k, unsigned int step) {
        if (!Dense || denseDirty[nodeEnumeration[k]] != 0)
          m_objective.prefetchMemoryContributions(nodeAt(k), step);
      };
      prefetchMemory(i + 9, 0);
      prefetchMemory(i + 6, 1);
      prefetchMemory(i + 3, 2);
    }
    InfoNode& current = nodeAt(i);

    // Moving another node can have taken this one along
    if (!(Dense ? denseDirty[nodeEnumeration[i]] != 0 : current.dirty) && !hasNoiseCandidates)
      continue;

    // If other nodes have moved here, don't move away in the first sweep
    if (m_joinedNodesStay && m_moduleMembers[current.index] > 1)
      continue;

    deltaFlow.startRound();

    // For all outlinks. Edges made on demand stay in the scratch space, where they are
    // read again below if the node moves.
    auto outEdges = Factored ? m_infomap->outEdges(current, m_outEdgeScratch) : current.outEdges();
    for (auto& e : outEdges) {
      const unsigned int neighbourModule = moduleIndex(*e.neighbour);
      deltaFlow.add(neighbourModule, DeltaFlowDataType(neighbourModule, e.flow, 0.0));
    }
    // For all inlinks
    auto inEdges = Factored ? m_infomap->inEdges(current, m_inEdgeScratch) : current.inEdges();
    for (auto& e : inEdges) {
      const unsigned int neighbourModule = moduleIndex(*e.neighbour);
      deltaFlow.add(neighbourModule, DeltaFlowDataType(neighbourModule, 0.0, e.flow));
    }

    // For random moves
    // The degree of a node with edges made on demand is the number of edges just made
    const auto numEdges = [](InfoNode::edge_iterator_wrapper& edges) { return static_cast<unsigned int>(edges.end() - edges.begin()); };
    if ((Factored ? numEdges(outEdges) + numEdges(inEdges) : current.degree()) <= m_infomap->maxDegreeForRandomMoves) {
      for (unsigned int j = 0; j < numRandomMoves; ++j) {
        const InfoNode& neighbour = *network[m_infomap->m_rand.randInt(0, networkSize - 1)];
        deltaFlow.add(neighbour.index, DeltaFlowDataType(neighbour.index, 0, 0));
      }
    }

    // Lossy: every current noise module is a candidate, linked or not
    for (unsigned int noiseModule : m_noiseCandidates) {
      if (m_moduleMembers[noiseModule] > 0)
        deltaFlow.add(noiseModule, DeltaFlowDataType(noiseModule, 0.0, 0.0));
    }

    // For not moving
    deltaFlow.add(current.index, DeltaFlowDataType(current.index, 0.0, 0.0));
    DeltaFlowDataType& oldModuleDelta = deltaFlow[current.index];
    oldModuleDelta.module = current.index; // Make sure index is correct if created new

    // Option to move to empty module (if node not already alone)
    if (m_moduleMembers[current.index] > 1 && !m_emptyModules.empty()) {
      deltaFlow.add(m_emptyModules.back(), DeltaFlowDataType(m_emptyModules.back(), 0.0, 0.0));
    }

    // For memory networks
    m_objective.addMemoryContributions(current, oldModuleDelta, deltaFlow);

    // For recorded teleportation
    m_objective.addTeleportationFlow(current, m_moduleFlowData, deltaFlow);

    auto* moduleDeltaEnterExit = deltaFlow.values();
    unsigned int numModuleLinks = deltaFlow.size();

    // Start at a random module. The order only decides between moves that are equally good.
    auto& moduleEnumeration = m_moduleEnumeration;
    moduleEnumeration.resize(numModuleLinks);
    const unsigned int firstModule = m_infomap->m_rand.randInt(0, numModuleLinks - 1);
    std::iota(moduleEnumeration.begin(), moduleEnumeration.end() - firstModule, firstModule);
    std::iota(moduleEnumeration.end() - firstModule, moduleEnumeration.end(), 0u);

    DeltaFlowDataType bestDeltaModule(oldModuleDelta);
    double bestDeltaCodelength = 0.0;
    DeltaFlowDataType strongestConnectedModule(oldModuleDelta);
    double deltaCodelengthOnStrongestConnectedModule = 0.0;

    // Old-module plogp terms are constant across every candidate of this node:
    // hoist them out of the per-candidate delta (see MapEquation::hoistOldSide).
    const OldSideTerms oldSide = m_objective.hoistOldSide(current, oldModuleDelta, m_moduleFlowData);

    // Within the layers, a module of another layer is no candidate. The node has no edge
    // to one here, but its physical node can be in one.
    const bool withinLayers = Factored && !m_nodeLayer.empty();
    const unsigned int currentLayer = withinLayers ? m_nodeLayer[nodeEnumeration[i]] : 0;

    // Bound the moves two at a time in vector registers. Below about six moves, filling the
    // registers takes as long as that saves.
    const bool haveBounds = numModuleLinks >= 6 && m_objective.boundsDeltaCodelength();
    if (haveBounds) {
      if (m_moveBounds.size() < numModuleLinks + 1)
        m_moveBounds.resize(2 * numModuleLinks + 1);
      m_objective.lowerBoundsOfDeltaCodelength(oldModuleDelta, oldSide, moduleDeltaEnterExit, moduleEnumeration.data(), numModuleLinks, m_moduleFlowData, m_moduleMembers, m_moveBounds.data());
    }

    // Find the move that minimizes the description length
    for (unsigned int k = 0; k < numModuleLinks; ++k) {
      auto j = moduleEnumeration[k];
      unsigned int otherModule = moduleDeltaEnterExit[j].module;
      if (withinLayers && m_moduleMembers[otherModule] != 0 && m_moduleLayer[otherModule] != currentLayer)
        continue;
      if (otherModule != current.index) {
        const double deltaCodelength = haveBounds
            ? deltaCodelengthUnlessWorse(m_moveBounds[k], bestDeltaCodelength, current, oldModuleDelta, oldSide, moduleDeltaEnterExit[j])
            : deltaCodelengthUnlessWorse(bestDeltaCodelength, current, oldModuleDelta, oldSide, moduleDeltaEnterExit[j]);

        if (deltaCodelength < bestDeltaCodelength - m_infomap->minimumSingleNodeCodelengthImprovement) {
          bestDeltaModule = moduleDeltaEnterExit[j];
          bestDeltaCodelength = deltaCodelength;
        }

        // Save strongest connected module to prefer if codelength improvement equal
        if (moduleDeltaEnterExit[j].deltaExit > strongestConnectedModule.deltaExit) {
          strongestConnectedModule = moduleDeltaEnterExit[j];
          deltaCodelengthOnStrongestConnectedModule = deltaCodelength;
        }
      }
    }

    // Prefer strongest connected module if equal delta codelength
    if (strongestConnectedModule.module != bestDeltaModule.module && deltaCodelengthOnStrongestConnectedModule <= bestDeltaCodelength + m_infomap->minimumSingleNodeCodelengthImprovement) {
      bestDeltaModule = strongestConnectedModule;
      bestDeltaCodelength = deltaCodelengthOnStrongestConnectedModule;
    }

    // Make best possible move
    if (bestDeltaModule.module != current.index) {
      unsigned int bestModuleIndex = bestDeltaModule.module;
      // Update empty module vector
      if (m_moduleMembers[bestModuleIndex] == 0) {
        m_emptyModules.pop_back();
      }
      if (m_moduleMembers[current.index] == 1) {
        m_emptyModules.push_back(current.index);
      }

#if INFOMAP_CHECK_INVARIANTS
      const double codelengthBeforeMove = m_objective.getCodelength();
#endif
      m_objective.updateCodelengthOnMovingNode(current, oldModuleDelta, bestDeltaModule, m_moduleFlowData, m_moduleMembers);
#if INFOMAP_CHECK_INVARIANTS
      checkMoveDelta(bestDeltaCodelength, codelengthBeforeMove, "the move loop");
#endif

      m_moduleMembers[current.index] -= 1;
      m_moduleMembers[bestModuleIndex] += 1;

      unsigned int oldModuleIndex = current.index;
      current.index = bestModuleIndex;
      if (Dense)
        denseModule[&current - first] = bestModuleIndex;
      // An empty module takes the layer of the node that moves into it
      if (withinLayers)
        m_moduleLayer[bestModuleIndex] = currentLayer;

      ++numMoved;

      InfoNode* nodeInOldModule = &current;
      unsigned int numLinkedNodesInOldModule = 0;
      // Mark neighbours as dirty
      const auto again = [](InfoNode::edge_iterator_wrapper& edges) { return InfoNode::edge_iterator_wrapper(edges.begin(), edges.end()); };
      for (auto& e : Factored ? again(outEdges) : current.outEdges()) {
        setDirty(*e.neighbour, true);
        if (moduleIndex(*e.neighbour) == oldModuleIndex) {
          nodeInOldModule = e.neighbour;
          ++numLinkedNodesInOldModule;
        }
      }
      for (auto& e : Factored ? again(inEdges) : current.inEdges()) {
        setDirty(*e.neighbour, true);
        if (moduleIndex(*e.neighbour) == oldModuleIndex) {
          nodeInOldModule = e.neighbour;
          ++numLinkedNodesInOldModule;
        }
      }

      // Move single connected nodes to same module
      if (numLinkedNodesInOldModule == 1 && m_moduleMembers[oldModuleIndex] == 1) {
        moveNodeToPredefinedModule(*nodeInOldModule, bestModuleIndex);
        ++numMoved;
        // Mark neighbours as dirty
        if ((Factored ? m_infomap->degree(*nodeInOldModule) : nodeInOldModule->degree()) > 1) {
          for (auto& e : Factored ? m_infomap->outEdges(*nodeInOldModule, m_movedOutEdgeScratch) : nodeInOldModule->outEdges())
            setDirty(*e.neighbour, true);
          for (auto& e : Factored ? m_infomap->inEdges(*nodeInOldModule, m_movedInEdgeScratch) : nodeInOldModule->inEdges())
            setDirty(*e.neighbour, true);
        }
      }
    } else {
      setDirty(current, false);
    }
  }

  return numMoved;
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline double InfomapOptimizer<Objective>::deltaCodelengthUnlessWorse(double bestDeltaCodelength, InfoNode& current, DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, DeltaFlowDataType& newModuleDelta)
{
  if (m_objective.boundsDeltaCodelength())
    return deltaCodelengthUnlessWorse(m_objective.lowerBoundOfDeltaCodelength(oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers), bestDeltaCodelength, current, oldModuleDelta, oldSide, newModuleDelta);
  return m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline double InfomapOptimizer<Objective>::deltaCodelengthUnlessWorse(double bound, double bestDeltaCodelength, InfoNode& current, DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, DeltaFlowDataType& newModuleDelta)
{
  // Far above the rounding of the bound and of the exact change
  constexpr double roundingMargin = 1e-13;
#if INFOMAP_CHECK_INVARIANTS
  const double deltaCodelength = m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
  if (bound > deltaCodelength + 0.1 * roundingMargin)
    throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("A move changes the codelength by {:.17g}, below its lower bound {:.17g}"), deltaCodelength, bound));
#endif
  if (bound > bestDeltaCodelength + m_infomap->minimumSingleNodeCodelengthImprovement + roundingMargin)
    return std::numeric_limits<double>::infinity();
  return m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
}

/**
 * Minimize the codelength by trying to move each node into best module, in parallel.
 *
 * For each node:
 * 1. Calculate the change in codelength for a move to each of its neighbouring modules or to an empty module
 * 2. Move to the one that reduces the codelength the most, if any.
 *
 * @return The number of nodes moved.
 */
template <typename Objective>
INFOMAP_HOT unsigned int InfomapOptimizer<Objective>::tryMoveEachNodeIntoBestModuleInParallel()
{
  // Get random enumeration of nodes
  auto& network = m_infomap->activeNetwork();
  auto& nodeEnumeration = m_nodeEnumeration;
  nodeEnumeration.resize(network.size());
  m_infomap->m_rand.getRandomizedIndexVector(nodeEnumeration);

  auto numNodes = static_cast<unsigned int>(nodeEnumeration.size());
  unsigned int numRandomMoves = std::min(m_infomap->numRandomMoves, numNodes);
  const unsigned int parallelMoveSweep = ++m_innerParallelMoveSweep;

  // Random-move targets in a flat array indexed by enumeration position, drawn
  // serially up front so the parallel sweep never touches the shared RNG.
  const bool useRandomMoves = numRandomMoves > 0;
  if (useRandomMoves) {
    m_randomMoveTargets.clear();
    m_randomMoveTargetOffsets.resize(numNodes + 1);
    m_randomMoveTargetOffsets[0] = 0;
    for (unsigned int i = 0; i < numNodes; ++i) {
      InfoNode& current = *network[nodeEnumeration[i]];
      bool wantRandomMoves = current.dirty
          && !(m_joinedNodesStay && m_moduleMembers[current.index] > 1)
          && current.degree() <= m_infomap->maxDegreeForRandomMoves;
      if (wantRandomMoves) {
        for (unsigned int j = 0; j < numRandomMoves; ++j) {
          unsigned int randIndex = m_infomap->m_rand.randInt(0, numNodes - 1);
          m_randomMoveTargets.push_back(nodeEnumeration[randIndex]);
        }
      }
      m_randomMoveTargetOffsets[i + 1] = static_cast<unsigned int>(m_randomMoveTargets.size());
    }
  }

  collectNoiseCandidates(m_objective, 0);
  const bool hasNoiseCandidates = !m_noiseCandidates.empty();

  auto& proposals = m_moveProposals;
  proposals.assign(numNodes, ParallelMoveProposal());

#ifdef _OPENMP
  const auto numThreads = static_cast<unsigned int>(std::max(1, omp_get_max_threads()));
#else
  const unsigned int numThreads = 1;
#endif
  if (m_threadDeltaFlow.size() < numThreads || m_threadDeltaFlow.front().capacity() < numNodes) {
    const unsigned int capacity = m_threadDeltaFlow.empty()
        ? numNodes
        : std::max(numNodes, m_threadDeltaFlow.front().capacity());
    m_threadDeltaFlow.clear();
    for (unsigned int i = 0; i < numThreads; ++i)
      m_threadDeltaFlow.emplace_back(capacity);
    m_threadModuleEnumeration.resize(numThreads);
  }

  std::exception_ptr sweepError;
#ifdef _OPENMP
#pragma omp parallel
#endif
  {
#ifdef _OPENMP
    const auto threadNum = static_cast<unsigned int>(omp_get_thread_num());
    if (threadNum == 0)
      m_infomap->recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#else
    const unsigned int threadNum = 0;
#endif
    auto& deltaFlow = m_threadDeltaFlow[threadNum];
    auto& moduleEnumeration = m_threadModuleEnumeration[threadNum];
    std::vector<double> deltaCodelengths;

    // Chunked dynamic scheduling: load varies per node (dirty nodes cluster),
    // but chunk size 1 costs one scheduler round-trip per iteration.
#ifdef _OPENMP
#pragma omp for schedule(dynamic, 512)
#endif
    for (unsigned int i = 0; i < numNodes; ++i) {
      // No exception may leave this OpenMP region: the first one is kept and
      // rethrown after the join.
      try {
        faultinjection::inject(faultinjection::Site::InnerParallelMoveLoop);
        // Once cancelled, drain the sweep without throwing (no exception may leave
        // this OpenMP region); the outer loop throws at its next checkpoint (#412).
        if (m_infomap->interruptRequested())
          continue;
        deltaFlow.startRound();

        // Pick nodes in random order
        prefetchVisits(network, nodeEnumeration, i);
        unsigned int nodeIndex = nodeEnumeration[i];
        InfoNode& current = *network[nodeIndex];

        if (!current.dirty && !hasNoiseCandidates)
          continue;

        // If other nodes have moved here, don't move away in the first sweep
        if (m_joinedNodesStay && m_moduleMembers[current.index] > 1)
          continue;

        // If no links connecting this node with other nodes, it won't move into others,
        // and others won't move into this. TODO: Always best leave it alone?
        // For memory networks, don't skip try move to same physical node!

        // For all outlinks
        for (auto& e : current.outEdges()) {
          InfoNode* neighbour = e.neighbour;
          deltaFlow.add(neighbour->index, DeltaFlowDataType(neighbour->index, e.flow, 0.0));
        }
        // For all inlinks
        for (auto& e : current.inEdges()) {
          InfoNode* neighbour = e.neighbour;
          deltaFlow.add(neighbour->index, DeltaFlowDataType(neighbour->index, 0.0, e.flow));
        }

        // For random moves
        if (useRandomMoves) {
          for (unsigned int t = m_randomMoveTargetOffsets[i]; t < m_randomMoveTargetOffsets[i + 1]; ++t) {
            InfoNode& neighbour = *network[m_randomMoveTargets[t]];
            deltaFlow.add(neighbour.index, DeltaFlowDataType(neighbour.index, 0.0, 0.0));
          }
        }

        // Lossy: every current noise module is a candidate, linked or not
        for (unsigned int noiseModule : m_noiseCandidates) {
          if (m_moduleMembers[noiseModule] > 0)
            deltaFlow.add(noiseModule, DeltaFlowDataType(noiseModule, 0.0, 0.0));
        }

        // For not moving
        deltaFlow.add(current.index, DeltaFlowDataType(current.index, 0.0, 0.0));
        DeltaFlowDataType& oldModuleDelta = deltaFlow[current.index];
        oldModuleDelta.module = current.index; // Make sure index is correct if created new

        // Option to move to empty module (if node not already alone)
        if (m_moduleMembers[current.index] > 1 && !m_emptyModules.empty()) {
          deltaFlow.add(m_emptyModules.back(), DeltaFlowDataType(m_emptyModules.back(), 0.0, 0.0));
        }

        // For memory networks
        m_objective.addMemoryContributions(current, oldModuleDelta, deltaFlow);

        // For recorded teleportation
        m_objective.addTeleportationFlow(current, m_moduleFlowData, deltaFlow);

        auto* moduleDeltaEnterExit = deltaFlow.values();
        unsigned int numModuleLinks = deltaFlow.size();

        DeltaFlowDataType bestDeltaModule(oldModuleDelta);
        double bestDeltaCodelength = 0.0;
        DeltaFlowDataType strongestConnectedModule(oldModuleDelta);
        double deltaCodelengthOnStrongestConnectedModule = 0.0;

        // Old-module plogp terms are constant across every candidate of this node
        // (per-thread stack local; reads m_moduleFlowData read-only). See
        // MapEquation::hoistOldSide.
        const OldSideTerms oldSide = m_objective.hoistOldSide(current, oldModuleDelta, m_moduleFlowData);

        // Price the moves, and find the two smallest changes of the codelength, with no move as 0
        double leastDelta = 0.0;
        double secondLeastDelta = std::numeric_limits<double>::infinity();
        deltaCodelengths.assign(numModuleLinks, 0.0);
        for (unsigned int j = 0; j < numModuleLinks; ++j) {
          if (moduleDeltaEnterExit[j].module == current.index)
            continue;
          const double delta = deltaCodelengthUnlessWorse(leastDelta, current, oldModuleDelta, oldSide, moduleDeltaEnterExit[j]);
          deltaCodelengths[j] = delta;
          secondLeastDelta = std::min(secondLeastDelta, std::max(leastDelta, delta));
          leastDelta = std::min(leastDelta, delta);
        }

        // The order of the modules decides only between moves that are about equally good, so a
        // clear best move needs none. Otherwise it is random, from a seed of the node and the
        // sweep, so that the threads do not share m_rand. Seeding costs more than most visits.
        moduleEnumeration.resize(numModuleLinks);
        std::iota(moduleEnumeration.begin(), moduleEnumeration.end(), 0u);
        if (!(secondLeastDelta > leastDelta + 2 * m_infomap->minimumSingleNodeCodelengthImprovement)) {
          Random moduleRand(static_cast<unsigned int>(m_infomap->seedToRandomNumberGenerator)
                            + 0x9e3779b9u * (nodeIndex + 1u)
                            + 0x85ebca6bu * parallelMoveSweep);
          moduleRand.getRandomizedIndexVector(moduleEnumeration);
        }

        // Find the move that minimizes the description length
        for (unsigned int k = 0; k < numModuleLinks; ++k) {
          auto j = moduleEnumeration[k];
          unsigned int otherModule = moduleDeltaEnterExit[j].module;
          if (otherModule != current.index) {
            double deltaCodelength = deltaCodelengths[j];

            if (deltaCodelength < bestDeltaCodelength - m_infomap->minimumSingleNodeCodelengthImprovement) {
              bestDeltaModule = moduleDeltaEnterExit[j];
              bestDeltaCodelength = deltaCodelength;
            }

            // Save strongest connected module to prefer if codelength improvement equal
            if (moduleDeltaEnterExit[j].deltaExit > strongestConnectedModule.deltaExit) {
              strongestConnectedModule = moduleDeltaEnterExit[j];
              deltaCodelengthOnStrongestConnectedModule = deltaCodelength;
            }
          }
        }

        // Prefer strongest connected module if equal delta codelength
        if (strongestConnectedModule.module != bestDeltaModule.module && deltaCodelengthOnStrongestConnectedModule <= bestDeltaCodelength + m_infomap->minimumSingleNodeCodelengthImprovement) {
          bestDeltaModule = strongestConnectedModule;
        }

        // Make best possible move
        if (bestDeltaModule.module == current.index) {
          auto& proposal = proposals[nodeIndex];
          proposal.clearDirty = true;
          proposal.nodeIndex = nodeIndex;
          continue;
        }

        auto& proposal = proposals[nodeIndex];
        proposal.valid = true;
        proposal.nodeIndex = nodeIndex;
        proposal.oldModule = current.index;
        proposal.newModule = bestDeltaModule.module;
        proposal.targetWasEmpty = m_moduleMembers[bestDeltaModule.module] == 0;
        proposal.oldDelta = oldModuleDelta;
        proposal.newDelta = bestDeltaModule;
      } catch (...) {
#ifdef _OPENMP
#pragma omp critical(InfomapParallelMoveError)
#endif
        if (!sweepError)
          sweepError = std::current_exception();
      }
    }
  }
  if (sweepError)
    std::rethrow_exception(sweepError);

  auto& selectedProposalIndices = m_acceptedProposalIndices;
  selectedProposalIndices.clear();
  selectedProposalIndices.reserve(numNodes);
  unsigned int numProposals = 0;
  unsigned int numFastAccepts = 0;
  unsigned int numSkippedChangedModule = 0;
  unsigned int numSkippedInvalidTarget = 0;
  unsigned int numSkippedRejectedRecheck = 0;

  if (m_moduleTouchedSweep.size() < numNodes)
    m_moduleTouchedSweep.resize(numNodes, 0);

  for (unsigned int nodeIndex : nodeEnumeration) {
    auto& proposal = proposals[nodeIndex];
    if (!proposal.valid)
      continue;
    ++numProposals;
    InfoNode& current = *network[proposal.nodeIndex];

    // The propose phase is read-only, so every proposal is evaluated against
    // the sweep-start snapshot. If the commit phase has not yet changed either
    // module, the proposal's deltas are still exact and the recheck (with its
    // edge iteration and delta re-evaluation) can be skipped.
    if (m_moduleTouchedSweep[proposal.oldModule] != parallelMoveSweep
        && m_moduleTouchedSweep[proposal.newModule] != parallelMoveSweep) {
#if INFOMAP_CHECK_INVARIANTS
      // The proposal's own delta saw the sweep-start total enter flow and module count, which
      // earlier commits may have changed, so check a delta taken now on the same flow deltas.
      const double codelengthBeforeMove = m_objective.getCodelength();
      const double deltaNow = getDeltaCodelength(current, proposal.oldDelta, proposal.newDelta);
#endif
      m_objective.updateCodelengthOnMovingNode(current, proposal.oldDelta, proposal.newDelta, m_moduleFlowData, m_moduleMembers);
#if INFOMAP_CHECK_INVARIANTS
      checkMoveDelta(deltaNow, codelengthBeforeMove, "a fast-accepted parallel move");
#endif
      m_moduleMembers[proposal.oldModule] -= 1;
      m_moduleMembers[proposal.newModule] += 1;
      current.index = proposal.newModule;
      m_moduleTouchedSweep[proposal.oldModule] = parallelMoveSweep;
      m_moduleTouchedSweep[proposal.newModule] = parallelMoveSweep;
      ++numFastAccepts;
      selectedProposalIndices.push_back(nodeIndex);
      continue;
    }

    if (current.index != proposal.oldModule) {
      ++numSkippedChangedModule;
      continue;
    }

    bool validMove = proposal.targetWasEmpty
        ? m_moduleMembers[proposal.oldModule] > 1 && m_moduleMembers[proposal.newModule] == 0
        : m_moduleMembers[proposal.newModule] > 0;
    if (!validMove) {
      ++numSkippedInvalidTarget;
      continue;
    }
    unsigned int oldModule = proposal.oldModule;
    unsigned int newModule = proposal.newModule;
    DeltaFlowDataType oldModuleDelta(oldModule, 0.0, 0.0);
    DeltaFlowDataType newModuleDelta(newModule, 0.0, 0.0);
    addDeltaFlow(current, oldModuleDelta, newModuleDelta);

    const double deltaCodelength = getDeltaCodelength(current, oldModuleDelta, newModuleDelta);
    if (deltaCodelength >= -m_infomap->minimumSingleNodeCodelengthImprovement) {
      ++numSkippedRejectedRecheck;
      continue;
    }

#if INFOMAP_CHECK_INVARIANTS
    const double codelengthBeforeMove = m_objective.getCodelength();
#endif
    m_objective.updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, m_moduleFlowData, m_moduleMembers);
#if INFOMAP_CHECK_INVARIANTS
    checkMoveDelta(deltaCodelength, codelengthBeforeMove, "a rechecked parallel move");
#endif

    m_moduleMembers[oldModule] -= 1;
    m_moduleMembers[newModule] += 1;
    current.index = newModule;
    m_moduleTouchedSweep[oldModule] = parallelMoveSweep;
    m_moduleTouchedSweep[newModule] = parallelMoveSweep;

    selectedProposalIndices.push_back(nodeIndex);
  }

  auto numMoved = static_cast<unsigned int>(selectedProposalIndices.size());
  Log(3).print("Inner-parallelization proposals: {}, accepted: {} (fast: {}), skipped after changed module: {}, invalid target: {}, rejected by recheck: {}\n",
               numProposals,
               numMoved,
               numFastAccepts,
               numSkippedChangedModule,
               numSkippedInvalidTarget,
               numSkippedRejectedRecheck);

  for (auto& proposal : proposals) {
    if (proposal.clearDirty)
      network[proposal.nodeIndex]->dirty = false;
  }

  for (unsigned int nodeIndex : selectedProposalIndices) {
    InfoNode& current = *network[nodeIndex];
    for (auto& e : current.outEdges())
      e.neighbour->dirty = true;
    for (auto& e : current.inEdges())
      e.neighbour->dirty = true;
  }

  relistEmptyModules();

  return numMoved;
}

template <typename Objective>
inline void InfomapOptimizer<Objective>::consolidateModules(bool replaceExistingModules)
{
  auto& network = m_infomap->activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  std::vector<InfoNode*> modules(numNodes, nullptr);
#if INFOMAP_CHECK_INVARIANTS
  for (const InfoNode* node : network) {
    if (moduleOf(*node) != node->index)
      throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("A node is in module {} but listed in module {}"), node->index, moduleOf(*node)));
  }
#endif

  InfoNode& firstActiveNode = *network[0];
  auto level = firstActiveNode.depth();
  auto leafLevel = m_infomap->depthOfFirstLeaf(); // cheap: uniform tree here, see its docs

  if (leafLevel == 1)
    replaceExistingModules = false;

  // When modules are merged, each new module takes over the node of its largest old one, so
  // that only the children of the smaller ones change parent. With new nodes, all leaves of
  // the network would do so in each pass, however few modules it merges.
  const bool mergeModules = replaceExistingModules && level == 1;
  std::vector<unsigned int> keptNode;

  // Release children pointers on current parent(s) to put new modules between
  for (auto& n : network) {
    n->parent->releaseChildren(); // Safe to call multiple times
  }

  if (mergeModules) {
    constexpr auto none = std::numeric_limits<unsigned int>::max();
    keptNode.assign(numNodes, none);
    for (unsigned int i = 0; i < numNodes; ++i) {
      auto& kept = keptNode[network[i]->index];
      if (kept == none || network[i]->childDegree() > network[kept]->childDegree())
        kept = i;
    }
    // The children keep the order of the network: those before the kept node go in front of
    // its own, the nearest first, and those after it go behind.
    for (unsigned int i = 0; i < numNodes; ++i) {
      unsigned int moduleIndex = network[i]->index;
      if (modules[moduleIndex] == nullptr) {
        modules[moduleIndex] = network[keptNode[moduleIndex]];
        m_infomap->root().addChild(modules[moduleIndex]);
      }
      if (i > keptNode[moduleIndex])
        modules[moduleIndex]->appendChildrenOf(*network[i]);
    }
    for (unsigned int i = numNodes; i-- > 0;) {
      unsigned int moduleIndex = network[i]->index;
      if (i < keptNode[moduleIndex])
        modules[moduleIndex]->prependChildrenOf(*network[i]);
    }
  } else {
    m_infomap->reserveNodes(numActiveModules());
    // Create the new module nodes and re-parent the active network from its common parent to the new module level
    for (unsigned int i = 0; i < numNodes; ++i) {
      InfoNode* node = network[i];
      unsigned int moduleIndex = node->index;
      if (modules[moduleIndex] == nullptr) {
        modules[moduleIndex] = &m_infomap->allocNode(m_moduleFlowData[moduleIndex]);
        modules[moduleIndex]->index = moduleIndex;
        node->parent->addChild(modules[moduleIndex]);
      }
      modules[moduleIndex]->addChild(node);
    }
    releaseModuleFlow();
  }

  // Aggregate the links between modules. Bucket them by source module with a counting
  // sort that keeps the network order, so each module pair sums its flows in the same
  // order as a sorted map would, then sum each bucket into a dense slot per target.
  const bool undirected = m_infomap->isUndirectedClustering();
  const bool virtualEdges = !undirected && !mergeModules && m_infomap->hasVirtualEdges(firstActiveNode);
  std::vector<unsigned int> bucketStart(numNodes + 1, 0);
  std::vector<std::pair<unsigned int, double>> bucketLinks;
  LinkQueue linkQueue;
  std::vector<unsigned int> slot(numNodes, std::numeric_limits<unsigned int>::max());
  std::vector<std::pair<unsigned int, double>> targets;
  std::vector<unsigned int> moduleInDegree(numNodes, 0);
  unsigned int numModuleLinks = 0;
  if (virtualEdges) {
    // Nodes without stored edges are bucketed themselves instead of their links, which
    // are then read one node at a time: a bucket of every link between modules is the
    // memory the nodes save by not storing them. The order of the sums is the same.
    std::vector<unsigned int> nodeStart(numNodes + 1, 0);
    for (auto& node : network)
      ++nodeStart[node->index + 1];
    for (unsigned int i = 0; i < numNodes; ++i)
      nodeStart[i + 1] += nodeStart[i];

    std::vector<unsigned int> bucketNodes(numNodes);
    {
      std::vector<unsigned int> fill(nodeStart.begin(), nodeStart.end() - 1);
      for (unsigned int i = 0; i < numNodes; ++i)
        bucketNodes[fill[network[i]->index]++] = i;
    }

    // Sum the flows of each module pair, ordered by (source, target)
    for (unsigned int m1 = 0; m1 < numNodes; ++m1) {
      targets.clear();
      for (unsigned int k = nodeStart[m1]; k < nodeStart[m1 + 1]; ++k) {
        for (auto& e : m_infomap->outEdges(*network[bucketNodes[k]], m_outEdgeScratch)) {
          const unsigned int m2 = e.neighbour->index;
          if (m2 == m1)
            continue;
          if (slot[m2] == std::numeric_limits<unsigned int>::max()) {
            slot[m2] = static_cast<unsigned int>(targets.size());
            targets.emplace_back(m2, e.flow);
          } else {
            targets[slot[m2]].second += e.flow;
          }
        }
      }
      std::sort(targets.begin(), targets.end(), [](const std::pair<unsigned int, double>& a, const std::pair<unsigned int, double>& b) { return a.first < b.first; });
      bucketStart[m1] = numModuleLinks;
      for (const auto& target : targets) {
        slot[target.first] = std::numeric_limits<unsigned int>::max();
        ++moduleInDegree[target.first];
        linkQueue.push(target);
        ++numModuleLinks;
      }
    }
  } else {
    for (auto& node : network) {
      for (auto& e : node->outEdges()) {
        unsigned int m1 = node->index, m2 = moduleOf(*e.neighbour);
        if (m1 != m2)
          ++bucketStart[(undirected && m1 > m2 ? m2 : m1) + 1];
      }
    }
    for (unsigned int i = 0; i < numNodes; ++i)
      bucketStart[i + 1] += bucketStart[i];

    bucketLinks.resize(bucketStart[numNodes]);
    {
      std::vector<unsigned int> fill(bucketStart.begin(), bucketStart.end() - 1);
      for (auto& node : network) {
        for (auto& e : node->outEdges()) {
          unsigned int m1 = node->index, m2 = moduleOf(*e.neighbour);
          if (m1 == m2)
            continue;
          // If undirected, the order may be swapped to aggregate the edge on an opposite one
          if (undirected && m1 > m2)
            std::swap(m1, m2);
          bucketLinks[fill[m1]++] = std::make_pair(m2, e.flow);
        }
      }
    }

    // The links are read, so the old modules can go
    if (mergeModules) {
      for (unsigned int i = 0; i < numNodes; ++i) {
        InfoNode* node = network[i];
        unsigned int moduleIndex = node->index;
        if (keptNode[moduleIndex] == i) {
          node->renew(m_moduleFlowData[moduleIndex]);
          node->index = moduleIndex;
        } else {
          node->destroyLifted();
        }
      }
      releaseModuleFlow();
    }

    // Sum the flows of each module pair, ordered by (source, target)
    for (unsigned int m1 = 0; m1 < numNodes; ++m1) {
      targets.clear();
      for (unsigned int k = bucketStart[m1]; k < bucketStart[m1 + 1]; ++k) {
        const auto& link = bucketLinks[k];
        if (slot[link.first] == std::numeric_limits<unsigned int>::max()) {
          slot[link.first] = static_cast<unsigned int>(targets.size());
          targets.push_back(link);
        } else {
          targets[slot[link.first]].second += link.second;
        }
      }
      std::sort(targets.begin(), targets.end(), [](const std::pair<unsigned int, double>& a, const std::pair<unsigned int, double>& b) { return a.first < b.first; });
      // The summed links are at most as many as the links of the buckets read so far, so they
      // can take over the front of the bucket array, with their module's range in bucketStart.
      bucketStart[m1] = numModuleLinks;
      for (const auto& target : targets) {
        slot[target.first] = std::numeric_limits<unsigned int>::max();
        ++moduleInDegree[target.first];
        bucketLinks[numModuleLinks++] = target;
      }
    }
  }
  bucketStart[numNodes] = numModuleLinks;

  // Add the aggregated edge flow structure to the new modules. The degrees are known, so the
  // edges are written without reading the modules at the other end.
  {
    std::vector<InfoEdge*> nextInEdge(numNodes, nullptr);
    for (unsigned int m = 0; m < numNodes; ++m) {
      if (modules[m] == nullptr)
        continue;
      modules[m]->makeEdges(bucketStart[m + 1] - bucketStart[m], moduleInDegree[m]);
      nextInEdge[m] = modules[m]->begin_inEdge();
    }
    for (unsigned int m1 = 0; m1 < numNodes; ++m1) {
      if (bucketStart[m1] == bucketStart[m1 + 1])
        continue;
      InfoNode* const source = modules[m1];
      InfoEdge* outEdge = source->begin_outEdge();
      for (unsigned int k = bucketStart[m1]; k < bucketStart[m1 + 1]; ++k) {
        const auto link = virtualEdges ? linkQueue.pop() : bucketLinks[k];
        *outEdge++ = { modules[link.first], link.second };
        *nextInEdge[link.first]++ = { source, link.second };
      }
    }
  }

  if (replaceExistingModules && level == 2) {
    Log(4) << "Consolidated sub-modules, removing modules...\n";
    unsigned int moduleIndex = 0;
    for (InfoNode& module : m_infomap->root()) {
      // Store current modular structure on the sub-modules
      for (auto& subModule : module)
        subModule.index = moduleIndex;
      ++moduleIndex;
    }
    m_infomap->root().replaceChildrenWithGrandChildren();
  }

  // Calculate the number of non-trivial modules
  m_infomap->m_numNonTrivialTopModules = 0;
  for (auto& module : m_infomap->root()) {
    if (module.childDegree() != 1)
      ++m_infomap->m_numNonTrivialTopModules;
  }

  m_objective.consolidateModules(modules);
  m_consolidatedObjective = m_objective;
}

template <typename Objective>
inline bool InfomapOptimizer<Objective>::restoreConsolidatedOptimizationPointIfNoImprovement(bool forceRestore)
{
  if (forceRestore || m_objective.getCodelength() >= m_consolidatedObjective.getCodelength() - m_infomap->minimumSingleNodeCodelengthImprovement) {
    m_objective = m_consolidatedObjective;
    return true;
  }
  return false;
}

#if INFOMAP_CHECK_INVARIANTS
template <typename Objective>
void InfomapOptimizer<Objective>::checkStartFromModules(const std::vector<FlowDataType>& expectedFlow, double expectedCodelength) const
{
  // The running sums of the moves round off with the codelength and the flow
  const double tolerance = 1e-9 * std::max({ 1.0, std::abs(expectedCodelength), m_infomap->rateScale() });
  const auto differs = [tolerance](double a, double b) { return std::abs(a - b) > tolerance; };
  if (differs(getCodelength(), expectedCodelength))
    throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("Starting from modules gives codelength {}, but moving the nodes there gives {}"), getCodelength(), expectedCodelength));
  for (std::size_t i = 0; i < expectedFlow.size(); ++i) {
    const auto& flow = m_moduleFlowData[i];
    const auto& expected = expectedFlow[i];
    if (differs(flow.flow, expected.flow) || differs(flow.enterFlow, expected.enterFlow) || differs(flow.exitFlow, expected.exitFlow))
      throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("Starting from modules gives module {} flow {}, enter flow {} and exit flow {}, but moving the nodes there gives {}, {} and {}"), i, flow.flow, flow.enterFlow, flow.exitFlow, expected.flow, expected.enterFlow, expected.exitFlow));
  }
}

template <typename Objective>
void InfomapOptimizer<Objective>::checkMoveDelta(double predictedDelta, double codelengthBefore, const char* where) const
{
  // The codelength is a difference of running plogp sums, so the rounding of one update scales
  // with the codelength and, through the enter and exit flow, with the Markov time.
  constexpr double tolerance = 1e-9;
  const double actualDelta = m_objective.getCodelength() - codelengthBefore;
  const double scale = std::max({ 1.0, std::abs(codelengthBefore), m_infomap->rateScale() });
  if (std::abs(actualDelta - predictedDelta) > tolerance * scale)
    m_infomap->failMoveDelta(where, predictedDelta, actualDelta);
}
#endif

} /* namespace infomap */

#endif // INFOMAP_OPTIMIZER_H_
