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
#include "RunControl.h"
#include "../core/FlowData.h"
#include "../core/InfoEdge.h"
#include "../core/InfoNode.h"
#include "../objective/MapEquationBase.h"
#include "../core/ModuleTree.h"
#include "../core/VirtualLeafEdges.h"
#include "../config/Config.h"
#include "../network/ClusterMap.h"
#include "../utils/Random.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

class Network;
struct ColumnarLevel;

/**
 * The search for the partition of a network with the shortest codelength.
 *
 * It holds a tree with the nodes of the network as leaf nodes, first as children of the root and
 * then in the modules it finds. An optimizer moves the nodes of the active network, which is the
 * leaf nodes or the top modules, between modules.
 *
 * The parts of the tree engine work on this tree and with this optimizer. The columnar engine has
 * data of its own, and ColumnarSearch makes its result into this tree. ARCHITECTURE.md describes the
 * two. The parts of the tree engine:
 *
 *  - TwoLevelSearch finds the modules of a two-level tree, with the help of SubModuleSearch
 *  - hierarchicalPartition() goes on from there: searchSuperModules() looks for modules of modules,
 *    recursivePartition() for modules within each module, and ModulePruning.h removes those that
 *    do not pay for their codebook
 *
 * They start searches of their own: in the nodes of one module, or in the network of the top
 * modules. Those share the RunControl of the main search and read the edges of its nodes.
 *
 * The functions here are in a file for each subject:
 *
 *  - PartitionSearch.cpp: makes the searches, and reads and flattens the tree
 *  - SearchNetwork.cpp: builds the leaf nodes
 *  - PartitionInput.cpp and TreeInput.cpp: start from a partition that is given
 */
class PartitionSearch {
public:
  // The main search of a run, or of one of the trials that run in parallel
  PartitionSearch(const Config& config, RunControl& control);

  PartitionSearch(const PartitionSearch&) = delete;
  PartitionSearch& operator=(const PartitionSearch&) = delete;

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

  // Make the leaf nodes from a network with flow. With the leaf level of a columnar search of the
  // same network they read their edges from it, where that is possible, and store none.
  void initNetwork(Network& network, std::shared_ptr<const ColumnarLevel> leafLevel = nullptr);

  // Make them from the children of a node in the tree of another search, in the order they have
  // there. As a super network, the nodes are modules, and their flow is the flow that enters them.
  void initNetwork(InfoNode& parent, bool asSuperNetwork = false, bool onlyLinkedNodes = false);

  // Whether the flow of the leaf nodes sums to 1, which checkInvariants() then checks. Not
  // checked until this is set.
  void setFlowSumsToOne(bool sumsToOne) noexcept { m_flowSumsToOne = sumsToOne; }

  /**
   * Start from cluster data that has been read.
   * @param resolvedModules the partition of a .clu file as from resolvePartition()
   * @param hard keep the nodes of a module together: search with the modules as leaf nodes,
   * which restoreHardPartition() replaces by the original nodes
   */
  void initPartition(const ClusterMap& clusterMap, const std::vector<unsigned int>& resolvedModules, bool hard = false);

  // Start from a module index for each leaf node
  void initPartition(const std::vector<unsigned int>& modules, bool hard = false);

  // Start from a tree that was read from input. Refuses one with a module of both nodes and
  // modules, and for a hard partition one of more than one level. nodesName says what the nodes
  // are, in the note about those that the network does not have.
  void initTreeInput(const TreePaths& paths, bool hard, const char* nodesName);

  // Start from, or go back to, a tree given as a path for each node
  void initTree(const NodePaths& tree);

  // ===================================================
  // Search
  // ===================================================

  // Search from the leaf nodes, or from the partition that the search was started with
  void run();

  bool haveHardPartition() const noexcept { return m_tree.haveCollapsedModules(); }

  void restoreHardPartition();

  // Take the codelength from the tree as it is
  void scoreTree() { m_hierarchicalCodelength = calcCodelengthOnTree(root(), true); }

  // Take away all modules, for another search from the leaf nodes
  void reset()
  {
    removeModules();
    restoreLeafNetworkTerms();
  }

  // ===================================================
  // Tree
  // ===================================================

  ModuleTree& tree() noexcept { return m_tree; }
  const ModuleTree& tree() const noexcept { return m_tree; }

  InfoNode& root() noexcept { return m_tree.root(); }
  const InfoNode& root() const noexcept { return m_tree.root(); }

  const std::vector<InfoNode*>& leafNodes() const noexcept { return m_tree.leafNodes(); }
  std::vector<InfoNode*>& activeNetwork() const noexcept { return *m_activeNetwork; }

  unsigned int numLeafNodes() const noexcept { return m_tree.numLeafNodes(); }
  unsigned int numTopModules() const noexcept { return m_tree.numTopModules(); }
  unsigned int numActiveModules() const { return m_optimizer->numActiveModules(); }
  // Those with more than one child when the search last counted them, which is what it decides by
  unsigned int numNonTrivialTopModules() const noexcept { return m_numNonTrivialTopModules; }
  // Those in the tree as it is, for the reports. A single module with all nodes is trivial too.
  unsigned int countNonTrivialTopModules() const { return numTopModules() == 1 ? 0 : countTopModulesOfManyNodes(); }

  bool haveModules() const noexcept { return m_tree.haveModules(); }
  bool haveNonTrivialModules() const noexcept { return numNonTrivialTopModules() > 0; }

  unsigned int maxTreeDepth() const { return m_tree.maxDepth(); }

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // The numbers, from 1, of the top modules that are noise modules
  std::vector<unsigned int> noiseTopModules() const;
#endif

  // ===================================================
  // Edges
  // ===================================================

  // The edges of a node. The leaf nodes of a network with its links in factored form have
  // none of their own (see VirtualLeafEdges), and neither have those of a columnar search (see
  // LeafLevelEdges): theirs are written to the scratch space and are valid until it is used
  // again. Every other node returns the edges it stores.
  //
  // While the search stays within the layers (--multilayer-layerwise-start), those leaf
  // nodes have the edges of their own layer only, and so have the modules built from them.
  using EdgeScratch = VirtualLeafEdges::Scratch;
  bool haveVirtualLeafEdges() const noexcept { return m_virtualLeafEdges != nullptr; }
  bool hasVirtualEdges(const InfoNode& node) const noexcept { return m_virtualLeafEdges != nullptr && m_virtualLeafEdges->owns(node); }
  bool hasLeafLevelEdges(const InfoNode& node) const noexcept { return m_tree.leafLevelEdges() != nullptr && m_tree.leafLevelEdges()->owns(node); }
  bool searchesWithinLayers() const noexcept { return m_searchesWithinLayers; }
  EdgeRange outEdges(InfoNode& node, EdgeScratch& scratch) const
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->outEdges(node, scratch, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->outEdges(node, scratch) : node.outEdges();
  }
  EdgeRange inEdges(InfoNode& node, EdgeScratch& scratch) const
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->inEdges(node, scratch, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->inEdges(node, scratch) : node.inEdges();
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
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->outDegree(node, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->outDegree(node) : node.outDegree();
  }
  unsigned int inDegree(const InfoNode& node) const noexcept
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->inDegree(node, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->inDegree(node) : node.inDegree();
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

  // The part of it for the root. The objective has it, except for a tree that is scored without it,
  // as the columnar search does with codes and corrections that the objective does not have.
  double getIndexCodelengthOfTree() const { return m_haveIndexCodelengthOfTree ? m_indexCodelengthOfTree : getIndexCodelength(); }
  void setIndexCodelengthOfTree(double codelength) noexcept
  {
    m_indexCodelengthOfTree = codelength;
    m_haveIndexCodelengthOfTree = true;
  }
  void useIndexCodelengthOfObjective() noexcept { m_haveIndexCodelengthOfTree = false; }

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

  // The setting, but 0 when the objective has no term for the number of modules. The search must
  // not hold back for a preference that the codelength does not have.
  unsigned int preferredNumberOfModules() const { return objective().hasParameters() ? m_config.preferredNumberOfModules : 0; }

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

  bool flowSumsToOne() const noexcept { return m_flowSumsToOne; }

  // Whether the running terms of the objective are for the leaf nodes, and not for modules
  bool objectiveTermsAreForLeafNetwork() const noexcept { return m_objectiveTermsAreForLeafNetwork; }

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
    m_control.askInterruptHandler();
    m_control.throwIfInterrupted();
  }

  void throwIfInterrupted() const { m_control.throwIfInterrupted(); }

  void recordTeamSize(unsigned int threads) const noexcept { m_control.recordTeamSize(threads); }

  // Whether the network is so large that searching it takes longer than to wake a team of threads
  bool isWorthThreads() const noexcept
  {
    constexpr unsigned int minNodes = 300;
    return numLeafNodes() >= minNodes;
  }

  /**
   * The depth of the leftmost branch. It takes a step for each level where maxTreeDepth() takes
   * one for each node, which is why the search uses it: consolidateModules() alone calls it
   * ~270k times per web-NotreDame trial. The two are equal only where all leaf nodes are on the
   * same level, as they are while modules are searched for. Never report this value.
   */
  unsigned int depthOfFirstLeaf() const noexcept;

  // ===================================================
  // Searches within the tree
  // ===================================================

  // A search for the modules within one module
  std::unique_ptr<PartitionSearch> makeSubSearch() const { return makeSubSearch(m_config.forSubInfomap()); }
  std::unique_ptr<PartitionSearch> makeSubSearch(Config config) const;

  // A search that proposes sub-modules of a module for coarse-tune. Lossy: a noise module is
  // split with the standard map equation. A lossy sub-search keeps a noise module whole, since
  // every split costs names the noise module saves, so the module-level moves could never take a
  // community back out of it; the near-collapse modules of the noise seeding got stuck that way.
  // The sub-modules are only proposals: the moves that follow are scored with the lossy objective.
  std::unique_ptr<PartitionSearch> makeCoarseTuneSearch(const InfoNode& module) const;

  // A search for modules of the top modules
  std::unique_ptr<PartitionSearch> makeSuperSearch() const;

  // ===================================================
  // For the parts of the search
  // ===================================================

  void setActiveNetworkFromLeafs() noexcept { m_activeNetwork = &m_tree.leafNodes(); }
  void setActiveNetworkFromChildrenOfRoot();

  Optimizer& optimizer() noexcept { return *m_optimizer; }

  // Each node of the active network in a module of its own, or in the modules given
  void initActivePartition() { m_optimizer->initPartition(); }
  void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow = {}) { m_optimizer->initPartitionFrom(modules, moduleFlow); }

  void consolidateModules(bool replaceExistingModules)
  {
    m_optimizer->consolidateModules(replaceExistingModules);
    m_numNonTrivialTopModules = countTopModulesOfManyNodes();
  }

  // The terms of the codelength for a log line, or nothing while the log is muted
  std::string codelengthText() const;

  // Remove all modules, or all modules within the top modules, which leaves those to be scored.
  // Returns the number of levels removed.
  unsigned int removeModules();
  unsigned int removeSubModules();

  // Replace the modules, on any number of levels, by one that has the whole codelength given. The
  // objective is left as it was.
  void putAllNodesInOneModule(double codelength);

  // Move the top modules together in memory, if they are few of those that were made
  void gatherTopModules();

  void updateNumNonTrivialTopModules() { m_numNonTrivialTopModules = countNonTrivialTopModules(); }

  void setHierarchicalCodelength(double codelength) noexcept { m_hierarchicalCodelength = codelength; }

  // False in a search within the tree
  bool networkHasLinks() const noexcept { return m_networkHasLinks; }

  // Whether this is the search that has the links of its leaf nodes in factored form
  bool ownsVirtualLeafEdges() const noexcept { return m_tree.virtualLeafEdges() != nullptr; }

  // Makes the search stay within the layers for as long as it exists
  class WithinLayers {
  public:
    explicit WithinLayers(PartitionSearch& search) : m_search(search) { m_search.m_searchesWithinLayers = true; }
    ~WithinLayers() { m_search.m_searchesWithinLayers = false; }
    WithinLayers(const WithinLayers&) = delete;
    WithinLayers& operator=(const WithinLayers&) = delete;

  private:
    PartitionSearch& m_search;
  };

private:
  // A search within the tree of another search, which has no optimizer yet
  PartitionSearch(const PartitionSearch& parent, Config config);

  // The engine takes 32 bits, so two seeds that differ only above those give the same run.
  static unsigned int engineSeed(const Config& config) { return static_cast<unsigned int>(config.seedToRandomNumberGenerator); }

  void initOptimizer();

  // ===================================================
  // The network
  // ===================================================

  void generateSubNetwork(Network& network, std::shared_ptr<const ColumnarLevel> leafLevel);
  void makeLeafNodes(const Network& network);
  void generateSubNetwork(InfoNode& parent, bool onlyLinkedNodes);

  // Search with the top modules as leaf nodes, as a hard partition keeps them whole
  void useModulesAsLeafNodes();

  void init();

  // Give the objective the terms of the network of the children of the root, which are the leaf
  // nodes only sometimes. Remember which, so that a partition of the leaf nodes is not scored
  // with the terms of a network of modules.
  void initObjectiveForNetwork()
  {
    objective().initNetwork(root());
    if (!isMainSearch())
      objective().initSubNetwork(root());
    m_objectiveTermsAreForLeafNetwork = root().firstChild() != nullptr && root().firstChild()->isLeaf();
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

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Whether a top module of a lossy run is noise: its naming cost
  // l_i = plogp(P_i) - sum_alpha plogp(p_alpha) exceeds lambda * H_i. The per-module leaf
  // sums (P_i, F_i, H_i) are carried on the module node by consolidateModules.
  bool isLossyNoiseModule(const InfoNode& module) const;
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

  // --- The tree ---
  ModuleTree m_tree;
  unsigned int m_numNonTrivialTopModules = 0;
  // Those of this tree, or for a search within the tree of another, those of that tree
  const VirtualLeafEdges* m_virtualLeafEdges = nullptr;

  // --- The network ---
  bool m_networkHasLinks = false;
  bool m_flowSumsToOne = false;
  double m_entropyRate = 0.0;
  double m_maxEntropy = 0.0;
  double m_maxFlow = 0.0;

  // --- The codelength ---
  double m_oneLevelCodelength = 0.0;
  double m_hierarchicalCodelength = 0.0;
  double m_indexCodelengthOfTree = 0.0;
  bool m_haveIndexCodelengthOfTree = false;
  bool m_objectiveTermsAreForLeafNetwork = false;

  // --- The state of the search ---
  // The nodes that the optimizer moves: the leaf nodes, or the top modules in m_moduleNodes
  std::vector<InfoNode*>* m_activeNetwork = nullptr;
  std::vector<InfoNode*> m_moduleNodes;

  // See WithinLayers
  bool m_searchesWithinLayers = false;

  std::unique_ptr<Optimizer> m_optimizer;
};

} // namespace infomap

#endif // PARTITION_SEARCH_H_
