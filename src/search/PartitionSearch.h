/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PARTITION_SEARCH_H_
#define PARTITION_SEARCH_H_

#include "Optimizer.h"
#include "ModuleSnapshot.h"
#include "RunControl.h"
#include "VirtualLeafEdges.h"
#include "../core/FlowData.h"
#include "../core/InfoEdge.h"
#include "../core/InfoNode.h"
#include "../core/MapEquationBase.h"
#include "../core/ObjectPool.h"
#include "../io/Config.h"
#include "../network/ClusterMap.h"
#include "../utils/Random.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

namespace infomap {

class Network;

class SearchProgress;

/**
 * The search for the partition of a network with the shortest codelength.
 *
 * It holds a tree with the nodes of the network as leaf nodes, first as children of the root and
 * then in the modules it finds. An optimizer moves the nodes of the active network, which is the
 * leaf nodes or the top modules, between modules.
 *
 *  - partition() finds the modules of a two-level tree. It moves the nodes, then the modules of
 *    nodes and so on, and tunes the result by moving nodes and parts of modules again.
 *  - hierarchicalPartition() goes on from there. It looks for modules of modules, and for
 *    modules within each module.
 *
 * Both start searches of their own: in the nodes of one module, or in the network of the top
 * modules. Those share the RunControl of the main search and read the edges of its nodes.
 *
 * The functions are in a file for each part of the search:
 *
 *  - PartitionSearch.cpp: makes the searches, and reads and flattens the tree
 *  - SearchNetwork.cpp: builds the leaf nodes, and aggregates their flow
 *  - PartitionInput.cpp: starts from a partition that is given
 *  - TwoLevelSearch.cpp, HierarchicalSearch.cpp and RecursiveSearch.cpp: search
 *  - ModulePruning.cpp: removes modules that do not pay for their codebook
 *  - SearchInvariants.cpp: checks of the flow and the codelength, in debug builds
 */
class PartitionSearch {
public:
  // The main search of a run, or of one of the trials that run in parallel
  PartitionSearch(const Config& config, RunControl& control);

  PartitionSearch(const PartitionSearch&) = delete;
  PartitionSearch& operator=(const PartitionSearch&) = delete;

  // Leave it to the main search to ask the host whether to stop
  void leaveInterruptHandler() noexcept { m_asksInterruptHandler = false; }

  // ===================================================
  // Settings and random numbers
  // ===================================================

  Config& getConfig() noexcept { return m_config; }
  const Config& getConfig() const noexcept { return m_config; }

  // Keeps an engine from setRandomEngine(), and seeds it again
  void setConfig(const Config& config)
  {
    m_config = config;
    m_rand.seed(engineSeed(config));
  }

  void reseed(unsigned int seed) { m_rand.seed(seed); }

  template <typename Engine>
  void setRandomEngine(Engine engine)
  {
    m_rand.setEngine(std::move(engine));
    m_rand.seed(engineSeed(m_config));
  }

  // ===================================================
  // Start
  // ===================================================

  // Make the leaf nodes from a network with flow
  void initNetwork(Network& network);

  // Make them from the children of a node in the tree of another search, in the order they have
  // there. As a super network, the nodes are modules, and their flow is the flow that enters them.
  void initNetwork(InfoNode& parent, bool asSuperNetwork = false, bool onlyLinkedNodes = false);

  // Whether the flow of the leaf nodes sums to 1, which checkInvariants() then checks. Not
  // checked until this is set.
  void setFlowSumsToOne(bool sumsToOne) noexcept { m_flowSumsToOne = sumsToOne; }

  // A partition resolved against the leaf nodes: a module index for each, ready for
  // initPartition(). It depends on the partition and the network only, so a run resolves it once
  // for all trials.
  struct ResolvedPartition {
    std::vector<unsigned int> modules;
    DuplicateClusterIds duplicates; // over the rows that reach a leaf node
  };

  // Map the ids of the rows to leaf nodes, the last row winning for a repeated node; number the
  // modules by ascending module id, counting only ids that got a node; and place the nodes no
  // row reached. The rows of a multilayer partition need the state ids of the network.
  ResolvedPartition resolvePartition(const PartitionRows& partition, const ClusterMap::LayerNodeToStateId* layerNodeToStateId = nullptr) const;

  /**
   * Start from cluster data that has been read.
   * @param resolvedModules the partition of a .clu file as from resolvePartition()
   * @param hard keep the nodes of a module together: search with the modules as leaf nodes,
   * which restoreHardPartition() replaces by the original nodes
   */
  void initPartition(const ClusterMap& clusterData, const std::vector<unsigned int>& resolvedModules, bool hard = false);

  // Start from a module index for each leaf node
  void initPartition(const std::vector<unsigned int>& modules, bool hard = false);

  // Start from a tree that was read from input. Refuses one with a module of both nodes and
  // modules, and for a hard partition one of more than one level. nodesName says what the nodes
  // are, in the note about those that the network does not have.
  void initTreeInput(const TreePaths& tree, bool hard, const char* nodesName);

  // Start from, or go back to, a tree given as a path for each node
  void initTree(const NodePaths& tree);

  /**
   * Make every leaf id of a tree the id of a state node. For higher-order networks, the row of a
   * physical node is expanded to its state nodes.
   * @param numNodesNotInNetwork set to the number of physical ids without a state node
   */
  NodePaths normalizeTreePaths(const TreePaths& tree, unsigned int& numNodesNotInNetwork) const;

  // ===================================================
  // Search
  // ===================================================

  // Search from the leaf nodes, or from the partition that the search was started with
  void run()
  {
    if (m_config.twoLevel)
      partition();
    else
      hierarchicalPartition();
  }

  bool haveHardPartition() const { return !m_originalLeafNodes.empty(); }

  void restoreHardPartition();

  // Take the codelength from the tree as it is
  void scoreTree() { m_hierarchicalCodelength = calcCodelengthOnTree(m_root, true); }

  // Take away all modules, for another search from the leaf nodes
  void reset()
  {
    removeModules();
    restoreLeafNetworkTerms();
  }

  // ===================================================
  // Tree
  // ===================================================

  InfoNode& root() noexcept { return m_root; }
  const InfoNode& root() const noexcept { return m_root; }

  const std::vector<InfoNode*>& leafNodes() const noexcept { return m_leafNodes; }
  std::vector<InfoNode*>& activeNetwork() const noexcept { return *m_activeNetwork; }

  unsigned int numLeafNodes() const noexcept { return static_cast<unsigned int>(m_leafNodes.size()); }
  unsigned int numTopModules() const noexcept { return m_root.childDegree(); }
  unsigned int numActiveModules() const { return m_optimizer->numActiveModules(); }
  // Those with more than one child
  unsigned int numNonTrivialTopModules() const noexcept { return m_numNonTrivialTopModules; }

  bool haveModules() const noexcept { return !m_root.isLeaf() && !m_root.firstChild->isLeaf(); }
  bool haveNonTrivialModules() const noexcept { return numNonTrivialTopModules() > 0; }

  // The number of levels below the root in the deepest branch, 1 without modules
  unsigned int maxTreeDepth() const;

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // The numbers, from 1, of the top modules that are noise modules
  std::vector<unsigned int> noiseTopModules() const;
#endif

  // ===================================================
  // Edges
  // ===================================================

  // The edges of a node. The leaf nodes of a network with its links in factored form have
  // none of their own (see VirtualLeafEdges): theirs are written to the scratch space and
  // are valid until it is used again. Every other node returns the edges it stores.
  //
  // While the search stays within the layers (--multilayer-layerwise-start), those leaf
  // nodes have the edges of their own layer only, and so have the modules built from them.
  using EdgeScratch = VirtualLeafEdges::Scratch;
  bool haveVirtualLeafEdges() const noexcept { return m_virtualLeafEdges != nullptr; }
  bool hasVirtualEdges(const InfoNode& node) const noexcept { return m_virtualLeafEdges != nullptr && m_virtualLeafEdges->owns(node); }
  bool searchesWithinLayers() const noexcept { return m_searchesWithinLayers; }
  InfoNode::edge_iterator_wrapper outEdges(InfoNode& node, EdgeScratch& scratch) const
  {
    return hasVirtualEdges(node) ? m_virtualLeafEdges->outEdges(node, scratch, leafEdgeScope()) : node.outEdges();
  }
  InfoNode::edge_iterator_wrapper inEdges(InfoNode& node, EdgeScratch& scratch) const
  {
    return hasVirtualEdges(node) ? m_virtualLeafEdges->inEdges(node, scratch, leafEdgeScope()) : node.inEdges();
  }

  // The first node that is accepted among those the node links to, or else those that link to it.
  // Null if there is none.
  template <typename Predicate>
  const InfoNode* findNeighbour(InfoNode& node, Predicate accept) const
  {
    EdgeScratch scratch;
    for (const InfoEdge& edge : outEdges(node, scratch)) {
      if (accept(*edge.neighbour))
        return edge.neighbour;
    }
    for (const InfoEdge& edge : inEdges(node, scratch)) {
      if (accept(*edge.neighbour))
        return edge.neighbour;
    }
    return nullptr;
  }
  unsigned int outDegree(const InfoNode& node) const noexcept
  {
    return hasVirtualEdges(node) ? m_virtualLeafEdges->outDegree(node, leafEdgeScope()) : node.outDegree();
  }
  unsigned int inDegree(const InfoNode& node) const noexcept
  {
    return hasVirtualEdges(node) ? m_virtualLeafEdges->inDegree(node, leafEdgeScope()) : node.inDegree();
  }
  unsigned int degree(const InfoNode& node) const noexcept { return outDegree(node) + inDegree(node); }

  // ===================================================
  // Codelength
  // ===================================================

  // What the search minimizes, with its running terms
  MapEquationBase& objective() { return m_optimizer->objective(); }
  const MapEquationBase& objective() const { return m_optimizer->objective(); }

  // The codelength of the modules of the active network, as the optimizer moves its nodes
  double getCodelength() const { return objective().getCodelength(); }
  double getIndexCodelength() const { return objective().getIndexCodelength(); }

  // The codelength of the tree
  double getHierarchicalCodelength() const noexcept { return m_hierarchicalCodelength; }

  // The codelength with all nodes in one module
  double getOneLevelCodelength() const noexcept { return m_oneLevelCodelength; }

  // The one-level codelength to compare the partition with. A lossy search has the lossless one
  // here, which does not depend on lambda, and prices one module as any other in its own.
  double referenceOneLevelCodelength() const
  {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (m_config.lossy)
      return objective().getOneLevelLossless();
#endif
    return getOneLevelCodelength();
  }

  // How much shorter the codelength is than with one module, as a part of the latter
  double relativeCodelengthSavings() const
  {
    const auto oneLevelCodelength = referenceOneLevelCodelength();
    return oneLevelCodelength < 1e-16 ? 0 : 1.0 - getHierarchicalCodelength() / oneLevelCodelength;
  }

  double calcCodelength(const InfoNode& parent) const { return objective().calcCodelength(parent); }

  double calcTreeCodelengthCost(unsigned int numTopModules) const { return objective().calcTreeCodelengthCost(numTopModules); }

  /**
   * Calculate and store the codelength of every module in the tree
   * @param includeRoot also calculate the codelength of the root
   * @return the hierarchical codelength
   */
  double calcCodelengthOnTree(InfoNode& root, bool includeRoot = true) const;

  // Of the link weights: the entropy rate of a walk on them, and the largest entropy of a node
  double entropyRate() const noexcept { return m_entropyRate; }
  double maxEntropy() const noexcept { return m_maxEntropy; }
  // The largest flow of a leaf node
  double maxFlow() const noexcept { return m_maxFlow; }

  // ===================================================
  // Checks
  // ===================================================

  // The scale of enter and exit flow. They are built from link flow scaled by the Markov time, so
  // their rounding grows with it, and so does the tolerance of every check on them.
  double rateScale() const { return std::max(1.0, m_config.markovTime); }

  // Flow invariants of the tree under `root`: total flow, no negative flow, enter and exit
  // flow that balance at every module, and module flow that equals the sum of its children.
  // Throws InfomapError naming `phase` on the first violation. Compiled in only when
  // INFOMAP_CHECK_INVARIANTS is set (debug, sanitizer and fuzz builds); a no-op otherwise.
#if INFOMAP_CHECK_INVARIANTS
  void checkInvariants(const InfoNode& root, const char* phase) const;
#else
  void checkInvariants(const InfoNode& /*root*/, const char* /*phase*/) const {}
#endif

  // ===================================================
  // For the optimizer
  // ===================================================

  // Whether this is no search within the tree of another
  bool isMainSearch() const noexcept { return m_isMain; }

  Random& random() noexcept { return m_rand; }

  bool isInterruptRequested() const noexcept { return m_control.isInterruptRequested(); }

  // Throws InterruptionError if the run is stopped
  void pollInterrupt()
  {
    if (m_asksInterruptHandler)
      m_control.askInterruptHandler();
    m_control.throwIfInterrupted();
  }

  void recordTeamSize(unsigned int threads) noexcept { m_control.recordTeamSize(threads); }

  // Room for that many more tree nodes, side by side in memory
  void reserveNodes(std::size_t numNodes) { m_nodePool.reserve(numNodes); }

  // A node from the pool of this search. It knows the pool, so that the functions of the node
  // that take nodes away can give them back.
  template <typename... Args>
  InfoNode& allocNode(Args&&... args)
  {
    InfoNode& node = *m_nodePool.alloc(std::forward<Args>(args)...);
    node.m_pool = &m_nodePool;
    return node;
  }

  // The block of memory that a node of the tree lies in: its first node and the number of them
  std::pair<InfoNode*, std::size_t> nodeBlockOf(const InfoNode& node) noexcept { return m_nodePool.chunkOf(&node); }

  /**
   * The depth of the leftmost branch. It takes a step for each level where maxTreeDepth() takes
   * one for each node, which is why the search uses it: consolidateModules() alone calls it
   * ~270k times per web-NotreDame trial. The two are equal only where all leaf nodes are on the
   * same level, as they are while modules are searched for. Never report this value.
   */
  unsigned int depthOfFirstLeaf() const noexcept;

private:
  // A search within the tree of another search, which has no optimizer yet
  PartitionSearch(const PartitionSearch& parent, const Config& config);

  // The engine takes 32 bits, so two seeds that differ only above those give the same run.
  static unsigned int engineSeed(const Config& config) { return static_cast<unsigned int>(config.seedToRandomNumberGenerator); }

  void initOptimizer();

  // ===================================================
  // Searches within the tree
  // ===================================================

  // A search for the modules within one module
  std::unique_ptr<PartitionSearch> makeSubSearch() const { return makeSubSearch(m_config.forSubInfomap()); }
  std::unique_ptr<PartitionSearch> makeSubSearch(const Config& config) const;

  // A search that proposes sub-modules of a module for coarse-tune. Lossy: a noise module is
  // split with the standard map equation. A lossy sub-search keeps a noise module whole, since
  // every split costs names the noise module saves, so the module-level moves could never take a
  // community back out of it; the near-collapse modules of the noise seeding got stuck that way.
  // The sub-modules are only proposals: the moves that follow are scored with the lossy objective.
  std::unique_ptr<PartitionSearch> makeCoarseTuneSearch(const InfoNode& module) const;

  // A search for modules of the top modules
  std::unique_ptr<PartitionSearch> makeSuperSearch() const;

  bool isFullNetwork() const noexcept { return m_isMain && m_aggregationLevel == 0; }
  bool isFirstLoop() const noexcept { return m_tuneIterationIndex == 0 && isFullNetwork(); }

  // ===================================================
  // The network
  // ===================================================

  void generateSubNetwork(Network& network);
  void makeLeafNodes(const Network& network);
  // Whether the leaf nodes can get their edges when asked from the links of the network in
  // factored form, instead of storing one for every link that form stands for
  bool canUseVirtualLeafEdges(const Network& network) const;

  void generateSubNetwork(InfoNode& parent, bool onlyLinkedNodes);
  class CloneIndices;
  struct InnerLinks;
  std::vector<bool> listLinkedChildren(const InfoNode& parent) const;
  InnerLinks findInnerLinks(InfoNode& parent, const CloneIndices& cloneIndices) const;

  // The parts of resolvePartition()
  std::unordered_map<unsigned int, unsigned int> leafIndexByStateId() const;
  void placeNodesWithoutModule(std::vector<unsigned int>& modules, unsigned int numModules, const std::unordered_map<unsigned int, unsigned int>& leafIndex) const;

  // Search with the top modules as leaf nodes, as a hard partition keeps them whole
  void useModulesAsLeafNodes();

  // The parts of initTree()
  void detachLeafNodes();
  void placeLeafNodesByPath(const NodePaths& tree);
  void placeLeafNodesWithoutPath();

  void init();

  // Set the enter and exit flow of the leaf nodes from their links and the teleportation
  void initEnterExitFlow();
  void initRegularizedEnterExitFlow();
  void addFlowOfOutEdges(InfoNode& node, EdgeScratch& edgeScratch);

  // Set all flow of the modules from the leaf nodes in them and their links
  void aggregateFlowValuesFromLeafToRoot();
  void aggregateNodeFlow();
  void aggregateLinkFlow();
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  void aggregateLayerTeleportation();
#endif

  void transformNodeFlowToEnterFlow(InfoNode& parent);
  void resetFlowOnModules();

  // Give the objective the terms of the network of the children of the root, which are the leaf
  // nodes only sometimes. Remember which, so that a partition of the leaf nodes is not scored
  // with the terms of a network of modules.
  void initObjectiveForNetwork()
  {
    objective().initNetwork(m_root);
    if (!isMainSearch())
      objective().initSubNetwork(m_root);
    m_objectiveTermsAreForLeafNetwork = m_root.firstChild != nullptr && m_root.firstChild->isLeaf();
  }

  // Call it with the leaf nodes as children of the root, after removeModules()
  void restoreLeafNetworkTerms()
  {
    if (!m_objectiveTermsAreForLeafNetwork)
      initObjectiveForNetwork();
  }

  // ===================================================
  // The tree
  // ===================================================

  unsigned int countTopModulesOfManyNodes() const;

  // The same, but a single module with all nodes is trivial too
  unsigned int calculateNumNonTrivialTopModules() const { return numTopModules() == 1 ? 0 : countTopModulesOfManyNodes(); }

  unsigned int removeModules();

  unsigned int removeSubModules(bool recalculateCodelengthOnTree);

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Whether a top module of a lossy run is noise: its naming cost
  // l_i = plogp(P_i) - sum_alpha plogp(p_alpha) exceeds lambda * H_i. The per-module leaf
  // sums (P_i, F_i, H_i) are carried on the module node by consolidateModules.
  bool isLossyNoiseModule(const InfoNode& module) const;
#endif

  // ===================================================
  // The optimizer
  // ===================================================

  void setActiveNetworkFromLeafs() noexcept { m_activeNetwork = &m_leafNodes; }
  void setActiveNetworkFromChildrenOfRoot();

  // Each node of the active network in a module of its own, or in the modules given
  void initActivePartition() { m_optimizer->initPartition(); }
  void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow = {}) { m_optimizer->initPartitionFrom(modules, moduleFlow); }

  // Returns the number of sweeps over the active network that shortened the code
  unsigned int optimizeActiveNetwork() { return m_optimizer->optimizeActiveNetwork(sweepRules()); }
  SweepRules sweepRules();

  void consolidateModules(bool replaceExistingModules)
  {
    m_optimizer->consolidateModules(replaceExistingModules);
    m_numNonTrivialTopModules = countTopModulesOfManyNodes();
  }

  // Returns true if the optimizer went back to the modules it last consolidated
  bool restoreConsolidatedOptimizationPointIfNoImprovement(bool forceRestore = false)
  {
    return m_optimizer->restoreConsolidatedOptimizationPointIfNoImprovement(forceRestore);
  }

  // The terms of the codelength for a log line, or nothing while the log is muted
  std::string codelengthText() const;

  // ===================================================
  // Two-level search
  // ===================================================

  void partition();

  // Fine-tune and coarse-tune in turn, as long as the code gets shorter
  void tuneTopModules(SearchProgress& progress);
  void tuneAndMerge(const char* name, unsigned int (PartitionSearch::*tune)());

  // Whether to end with all nodes in one module instead
  bool isWorseThanOneModule() const;
  void putAllNodesInOneModule();

  // Set the index and the codelength of the modules, and the codelength of the tree
  void scoreTopModules();

  void findTopModulesRepeatedly(unsigned int maxLevels);

  // Merging leaves the few top modules spread over the memory of all modules that the first pass
  // made. Move them to a block of their own and give back the rest, if that is much.
  void gatherTopModules();

  void findTopModulesWithinLayers();

  // Start from the leaf nodes again, each in the top module it is in
  void moveLeafNodesToTopModules();

  /**
   * Number the top modules in their order, and give each leaf node the index of its module.
   * @return false if a leaf node is not a child of a top module. The indices are then not
   * complete.
   */
  bool indexTwoLevelTree() noexcept;

  /**
   * Delete the modules of a two-level tree and leave the leaf nodes without siblings, for
   * consolidateModules() to put in new modules. It gives them new siblings anyway, and going
   * through m_leafNodes is much faster than following the old ones through memory.
   */
  void removeTopModulesOfLeafNodes() noexcept;

  // Move the leaf nodes again. Returns the number of effective core loops.
  unsigned int fineTune();

  // After a fine-tuning, let the next one visit only the leaf nodes in or beside a module
  // that has changed since, and those that the last one did not settle.
  void leaveOutSettledLeafs(const std::vector<unsigned int>& modules);

  // Split every module in sub-modules, and move those. Returns the number of effective core loops.
  unsigned int coarseTune();

  // The modules the last coarse-tuning started from and the sub-modules it found in them.
  // The leaf nodes are listed module by module, in the order of the tree.
  struct SearchedModules {
    struct Module {
      unsigned int start;
      unsigned int size;
      unsigned int numSubModules;
      FlowData data;
    };
    std::vector<Module> modules;
    std::vector<unsigned int> leaves;
    std::vector<unsigned int> subModules;

    // Numbered over all modules, by the index of the leaf node
    std::vector<unsigned int> subModuleOfEachLeaf() const;
  };

  // Search within each top module for m_searchedModules, shared between threads
  void searchTopModulesForSubModules();
  void prefetchLeafNodes(const unsigned int* leaves, unsigned int numLeaves) const;

  /**
   * Fill in the sub-modules of the modules that the last coarse-tuning searched as they
   * are now.
   * @return the places of the modules left to search
   */
  std::vector<unsigned int> reuseSubModules(const std::vector<InfoNode*>& modules, SearchedModules& searched);

  /**
   * Partition a module on its own and write the sub-module found for each of its children,
   * from zero, in their order.
   * @return the number of sub-modules
   */
  unsigned int findSubModules(InfoNode& module, unsigned int* subModules) const;

  // Give each leaf node the sub-module that the last coarse-tuning found it in, if any
  void storeSubModules();

  // A two-level search on the network of top modules
  struct SuperModuleSearch {
    std::vector<unsigned int> superModules; // The super module of each top module
    std::vector<double> superModuleCodelengths; // The index codebook of each super module above its modules
    unsigned int numSuperModules = 0;
    double codelength = 0.0;
    double indexCodelength = 0.0;
  };

  // With onlyLinkedModules the search leaves out the modules without links to other
  // modules, which end alone in it either way. Its codelengths then cover the searched
  // modules only, so the result serves as merge candidates and not as a level of the tree.
  SuperModuleSearch searchSuperModules(bool onlyLinkedModules = false);

  /**
   * Merge the modules that the super-module search puts in the same super module,
   * one super module at a time, where the merged module shortens the two-level code.
   * A multilevel search keeps the super modules that code shorter as a level above
   * their modules.
   * @return the number of super modules merged into one module
   */
  unsigned int mergeSuperModules();

  // ===================================================
  // Hierarchical search
  // ===================================================

  void hierarchicalPartition();

  // Go on from a tree of more than two levels, which was given
  void refineTree();

  // Fine-tune the leaf nodes of each module whose children are all leaf modules
  void fineTuneBottomModules();
  void fineTuneSubModules(InfoNode& module);

  /**
   * Find super modules applying the whole two-level algorithm on the
   * top modules iteratively
   * @return number of levels created
   */
  unsigned int findHierarchicalSuperModules();

  // Look for modules within each module, and within those. Returns the number of levels.
  unsigned int recursivePartition();

  // Modules on one level, or the leaf modules at the end of each branch
  struct ModulesToSearch {
    std::vector<InfoNode*> modules;
    unsigned int level = 1; // Of the deepest
    double flow = 0.0;
    double codelength = 0.0;
  };
  ModulesToSearch topModules();
  ModulesToSearch leafModules();

  struct ModuleRecord;

  void searchWithinModules(const ModulesToSearch& start, std::vector<ModuleRecord>& records) const;

  // Add up the codelength of the tree from the records, level by level. Returns the number of levels.
  unsigned int addUpLevels(const ModulesToSearch& start, const std::vector<ModuleRecord>& records, SearchProgress& progress);

  // Search within each module, each with its own record. Those with fewer children than
  // minChildDegree get no task of their own.
  void spawnPartitionTasks(const std::vector<InfoNode*>& modules, unsigned int level, std::vector<ModuleRecord>& records, unsigned int minChildDegree) const;

  // The body of a task: partitionModule(), with any exception kept on the record
  void partitionModuleRecursively(InfoNode& module, unsigned int level, ModuleRecord& record) const noexcept;

  // Search for modules within a module, and then within those
  void partitionModule(InfoNode& module, unsigned int level, ModuleRecord& record) const;

  static bool canHaveSubModules(const InfoNode& module);
  bool isBetterWithSubModules(const InfoNode& module, const PartitionSearch& subSearch, unsigned int subModuleLevel) const;

  // Put the nodes of a module in new modules within it, as a search on them found. Returns those.
  std::vector<InfoNode*> moveIntoSubModules(InfoNode& module, std::unique_ptr<PartitionSearch> subSearch) const;

  /**
   * Dissolve every intermediate module whose index codebook no longer pays for
   * itself: its children move into its parent, one level up. Best-first over the
   * whole tree; each gain is priced through the objective on the spliced tree.
   * @return the number of modules dissolved
   */
  unsigned int dissolveUnprofitableModules();

  /**
   * Flatten every module whose sub-tree codes worse than the module as a leaf
   * module of all the leaves under it. Bottom-up, so a module is judged on what is
   * left below it. Only -F on a seeded tree needs it: there the search keeps levels
   * from the seed that no accept test has compared with the module flat.
   * @return the number of modules flattened
   */
  unsigned int flattenUnprofitableModules();

  // ===================================================
  // Checks
  // ===================================================

#if INFOMAP_CHECK_INVARIANTS
  // The codelength the search tracked must be the one the objective prices on the partition it
  // ended on, and the codelength that recursivePartition compared for a module must be the one
  // of the subtree it kept. Throws InfomapError naming `phase` on a mismatch.
  void checkCodelength(double tracked, double priced, const char* phase) const;
  void checkPartitionCodelength() const;
#endif

  // ===================================================
  // Members
  // ===================================================

  VirtualLeafEdges::Scope leafEdgeScope() const noexcept
  {
    return m_searchesWithinLayers ? VirtualLeafEdges::Scope::WithinLayer : VirtualLeafEdges::Scope::All;
  }

  Config m_config;
  RunControl& m_control;
  Random m_rand;
  const bool m_isMain;
  // A trial that runs in parallel with others leaves the handler of the host alone
  bool m_asksInterruptHandler = true;

  // --- The tree ---
  // The nodes live in the pool, so it is declared before the root and outlives it
  ObjectPool<InfoNode> m_nodePool;
  // The edges of the leaf nodes, in one block instead of one per node
  std::unique_ptr<InfoEdge[]> m_leafEdges;
  InfoNode m_root;
  std::vector<InfoNode*> m_leafNodes;
  // While the modules of a hard partition are the leaf nodes
  std::vector<InfoNode*> m_originalLeafNodes;
  unsigned int m_numNonTrivialTopModules = 0;

  // The edges of the leaf nodes built from a network with its links in factored form.
  // The search that built them owns them. A search within its tree reads the edges of its
  // nodes through the pointer.
  std::unique_ptr<VirtualLeafEdges> m_ownVirtualLeafEdges;
  const VirtualLeafEdges* m_virtualLeafEdges = nullptr;

  // --- The network ---
  // False in a search within the tree
  bool m_networkHasLinks = false;
  bool m_flowSumsToOne = false;
  double m_entropyRate = 0.0;
  double m_maxEntropy = 0.0;
  double m_maxFlow = 0.0;

  // --- The codelength ---
  double m_oneLevelCodelength = 0.0;
  double m_hierarchicalCodelength = 0.0;
  bool m_objectiveTermsAreForLeafNetwork = false;

  // --- The state of the search ---
  // The nodes that the optimizer moves: the leaf nodes, or the top modules in m_moduleNodes
  std::vector<InfoNode*>* m_activeNetwork = nullptr;
  std::vector<InfoNode*> m_moduleNodes;

  unsigned int m_tuneIterationIndex = 0;
  unsigned int m_aggregationLevel = 0;
  // Set while findTopModulesWithinLayers() moves nodes
  bool m_searchesWithinLayers = false;

  SearchedModules m_searchedModules;

  // What the last fine-tuning ended with, and the leaf nodes it left to visit. Any other leaf
  // node was weighed against its surroundings and stayed.
  struct FineTuned {
    ModuleSnapshot modules;
    std::vector<bool> isUnsettled;
  };
  FineTuned m_fineTuned;

  // The search mergeSuperModules ended on without merging, for findHierarchicalSuperModules
  SuperModuleSearch m_superModuleSearch;
  bool m_haveSuperModuleSearch = false;

  std::unique_ptr<Optimizer> m_optimizer;
};

} // namespace infomap

#endif // PARTITION_SEARCH_H_
