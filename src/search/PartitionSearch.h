/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PARTITION_SEARCH_H_
#define PARTITION_SEARCH_H_

#include "tree/Optimizer.h"
#include "RunControl.h"
#include "PartitionTree.h"
#include "SubModules.h"
#include "../config/Config.h"
#include "../core/FlowData.h"
#include "../core/InfoNode.h"
#include "../network/ClusterMap.h"
#include "../network/InitialPartition.h"
#include "../network/LinkStatistics.h"
#include "../utils/Random.h"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

class Network;
struct NetworkFlow;
class ColumnarStack;
struct ColumnarLevel;

/**
 * The search for the partition of a network with the shortest codelength.
 *
 * It has a PartitionTree with the nodes of the network as leaf nodes, first as children of the root
 * and then in the modules it finds. An optimizer moves the nodes of the active network, which is
 * the leaf nodes or the top modules, between modules.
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
 *  - PartitionSearch.cpp: makes the searches, and starts them from a network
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

  // Make the leaf nodes from a network and its flow, or as the tree of another search has done from
  // the same network. See PartitionTree::makeLeafNodes(). A caller that has the statistics of the
  // links can release their weights first.
  void initNetwork(const Network& network, const NetworkFlow& flow);
  void initNetwork(const Network& network, const NetworkFlow& flow, LinkStatistics links, std::shared_ptr<const ColumnarLevel> leafLevel);
  void initNetwork(const Network& network, const NetworkFlow& flow, const PartitionTree& other, std::shared_ptr<const ColumnarLevel> leafLevel);

  // Make them from the nodes of a module in the tree of another search, in the order they have
  // there, or from its top modules, whose flow is then the flow that enters them. The search has to
  // be from makeSubSearch() or makeCoarseTuneSearch(), or from makeSuperSearch().
  void initSubNetwork(const PartitionTree& source, InfoNode& module);
  void initSuperNetwork(PartitionTree& source, bool onlyLinkedModules = false);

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

  // The same from the stack of the columnar search, whose leaf nodes have the numbers of those of the
  // tree. The paths of all nodes would take more memory than the stack.
  void initTree(const ColumnarStack& stack);

  // ===================================================
  // Search
  // ===================================================

  // Search from the leaf nodes, or from the partition that the search was started with
  void run();

  // Take away all modules, for another search from the leaf nodes
  void reset()
  {
    m_tree.removeModules();
    m_tree.restoreLeafNetworkTerms();
  }

  // ===================================================
  // State
  // ===================================================

  // The partition that the search has found, or is at
  PartitionTree& tree() noexcept { return m_tree; }
  const PartitionTree& tree() const noexcept { return m_tree; }

  // The nodes that the optimizer moves, and the number of modules that it has them in
  const std::vector<InfoNode*>& activeNetwork() const noexcept { return *m_activeNetwork; }
  unsigned int numActiveModules() const { return m_optimizer->numActiveModules(); }

  // The codelength of those modules. That of the tree is in the tree.
  double getCodelength() const { return m_tree.objective().getCodelength(); }
  double getIndexCodelength() const { return m_tree.objective().getIndexCodelength(); }

  // ===================================================
  // For the optimizer
  // ===================================================

  // Whether this is no search within the tree of another
  bool isMainSearch() const noexcept { return m_tree.isWholeNetwork(); }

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
    return m_tree.numLeafNodes() >= minNodes;
  }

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

  // A search for modules of the top modules, with at most `tuneIterationLimit` - 1 tune
  // iterations after it has built them, or as many as shorten the code if 0
  std::unique_ptr<PartitionSearch> makeSuperSearch(unsigned int tuneIterationLimit = 0) const;

  // ===================================================
  // For the parts of the search
  // ===================================================

  void setActiveNetworkFromLeafs() noexcept { m_activeNetwork = &m_tree.moduleTree().leafNodes(); }
  void setActiveNetworkFromChildrenOfRoot();

  Optimizer& optimizer() noexcept { return *m_optimizer; }

  // From the two-level search to the recursive search that follows it
  SubModules& subModules() noexcept { return m_subModules; }

  // Each node of the active network in a module of its own, or in the modules given
  void initActivePartition() { m_optimizer->initPartition(); }
  void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow = {}) { m_optimizer->initPartitionFrom(modules, moduleFlow); }

  void consolidateModules(OldModules oldModules)
  {
    m_optimizer->consolidateModules(oldModules);
    m_tree.setNumNonTrivialTopModules(m_tree.countTopModulesOfManyNodes());
  }

  // The terms of the codelength for a log line, or nothing while the log is muted
  std::string codelengthText() const;

  // Move the top modules together in memory, if they are few of those that were made
  void gatherTopModules();

private:
  // A search within the tree of another search
  PartitionSearch(const PartitionSearch& parent, Config config, bool nodesAreModules);

  // The engine takes 32 bits, so two seeds that differ only above those give the same run.
  static unsigned int engineSeed(const Config& config) { return static_cast<unsigned int>(config.seedToRandomNumberGenerator); }

  void initOptimizer();

  // Before and after the tree gets the leaf nodes of a network
  void prepareForNetwork(const Network& network);
  void scoreNetwork(const Network& network, const NetworkFlow& flow);
  void scoreSubNetwork();

  // The parts of initTree()
  void initTwoLevelTree(const std::vector<unsigned int>& modules);
  void scoreNewTree(std::size_t numLevels);

  Config m_config;
  RunControl& m_control;
  Random m_rand;

  PartitionTree m_tree;

  // Whether the leaf nodes are modules in the tree of another search: in a search for modules of
  // modules, and in each search within the modules that it finds. The walker is coded as entering
  // a module, which has a codeword of its own. So what an objective knows of the nodes of the
  // network, as their physical nodes and meta data, has no part in it.
  const bool m_nodesAreModules;

  // The nodes that the optimizer moves: the leaf nodes, or the top modules in m_moduleNodes
  std::vector<InfoNode*>* m_activeNetwork = nullptr;
  std::vector<InfoNode*> m_moduleNodes;

  std::unique_ptr<Optimizer> m_optimizer;
  SubModules m_subModules;
};

} // namespace infomap

#endif // PARTITION_SEARCH_H_
