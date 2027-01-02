/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPTIMIZER_FOR_H_
#define OPTIMIZER_FOR_H_

#include "ActiveNodes.h"
#include "BestMove.h"
#include "Optimizer.h"
#include "../../core/EdgeScratch.h"
#include "../../core/InfoEdge.h"
#include "../../objective/MapEquationBase.h"
#include "../PartitionSearch.h"
#include "../../core/FlowData.h"
#include "../../core/InfoNode.h"
#include "../../objective/MapEquation.h"
#include "../../utils/Range.h"
#include "../../utils/VectorMap.h"
#include "../PartitionTree.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace infomap {

/**
 * The optimizer for one objective.
 *
 * The objective is that of the tree. The type of it is known here, so the compiler can inline the
 * short functions in the sweeps, where the search spends most of its time.
 *
 * The functions are in a file for each part, which Optimizer.cpp compiles for every objective:
 *
 *  - OptimizerStart.h: puts the nodes in modules to start from
 *  - OptimizerSweep.h: moves the nodes, one at a time
 *  - OptimizerParallelSweep.h: moves them with several threads
 *  - OptimizerConsolidation.h: makes tree nodes of the modules
 */
template <typename Objective>
class OptimizerFor final : public Optimizer {
  // The flow between a node and a module, with what else the objective needs to price a move
  using Delta = typename Objective::DeltaFlowDataType;
  using Edges = EdgeRange;

public:
  OptimizerFor(PartitionSearch& search, Objective& objective) : m_search(search), m_tree(search.tree()), m_objective(objective) {}

  void initPartition() override;
  void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow) override;
  void releaseSearchBuffers() override;
  unsigned int numActiveModules() const override { return static_cast<unsigned int>(m_search.activeNetwork().size() - m_emptyModules.size()); }

  void setNodesToVisit(const std::vector<bool>& toVisit) override;
  std::vector<bool> nodesToVisit() const override;
  unsigned int optimizeActiveNetwork(const SweepRules& rules) override;
  void moveActiveNodesToPredefinedModules(const std::vector<unsigned int>& modules) override;
  unsigned int mergeActiveNodeGroups(const std::vector<unsigned int>& groups, const std::vector<double>* maxCodebookIncrease) override;

  void consolidateModules(OldModules oldModules) override;
  bool hasImprovedSinceConsolidated() const override;
  void restoreConsolidatedCodelength() override { m_objective = m_consolidatedObjective; }

private:
  const Config& config() const noexcept { return m_search.getConfig(); }

  // ----------------------------------- Start -----------------------------------

  void initPartitionFromModules(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow);

  // List the module of each active node, and that all are to be visited
  void initNodes();

  // A search within the layers needs the layer of each node and of each module
  void initLayers();

  // Room for the flow of a module for each active node
  void reserveModuleFlow();

  // The flow of the modules that the active nodes are in, from the nodes and their links
  void sumModuleFlow();

  void relistEmptyModules();

#if INFOMAP_CHECK_INVARIANTS
  // Throws if initPartitionFrom() ends elsewhere than moving the nodes to the modules does
  void checkStartFromModules(const std::vector<ModuleFlowData>& expectedFlow, double expectedCodelength) const;
#endif

  // ------------------------------- Make one move -------------------------------

  // Put the node in the new module, and the flow, the codelength and the number of nodes in the
  // modules right
  void makeMove(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta);

  // The same for a move chosen for its change of the codelength, which a debug build checks
  void makeMove(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta, double predictedDelta, const char* where);

  // Call it before the move
  void updateEmptyModules(unsigned int oldModule, unsigned int newModule);

  void moveNodeToModule(InfoNode& current, unsigned int newModule);

  // Add the flow between a node and the module it is in, and one that it may move to
  void addDeltaFlow(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta);

  double getDeltaCodelength(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta);

  // The change of the codelength of a move, or infinity if it is certain to be worse than the
  // best one so far. Most moves are, by far more than the bound is off.
  double deltaCodelengthUnlessWorse(double bestDeltaCodelength, InfoNode& current, Delta& oldModuleDelta, const OldSideTerms& oldSide, Delta& newModuleDelta);
  double deltaCodelengthUnlessWorse(double bound, double bestDeltaCodelength, InfoNode& current, Delta& oldModuleDelta, const OldSideTerms& oldSide, Delta& newModuleDelta);

#if INFOMAP_CHECK_INVARIANTS
  // The delta an accepted move was chosen on must be the change it made to the codelength of the
  // objective. A wrong delta steers the search without breaking any bookkeeping, so neither the
  // flow invariants nor a recomputed codelength can see it.
  void checkMoveDelta(double predictedDelta, double codelengthBefore, const char* where) const;

  // Tell the observer, if there is one, of a move that is weighed and of the partition that the
  // nodes are in (see SearchObserver.h)
  void observeMove(const InfoNode& node, unsigned int newModule, double deltaCodelength) const;
  void observePartition() const;
#endif

  // ----------------------------------- Sweep -----------------------------------

  // Sweep until the code gets no shorter. Returns the number of sweeps that shortened it.
  unsigned int sweepRepeatedly(const SweepRules& rules);

  // Visit the nodes in random order, and move each to the best module. Returns the number of
  // nodes moved.
  unsigned int sweep();

  // The sweep compiled for nodes that store their edges and may join any module, and (Factored)
  // with what links in factored form add, which is edges made on demand and a search within the
  // layers. The first has none of the checks of the second.
  template <bool Factored>
  unsigned int sweepNodesWhereTheyAre();
  template <bool Factored, bool SideBySide>
  unsigned int sweepFor();

  template <bool SideBySide>
  void listNodesToVisit(const SweptNodes<SideBySide>& nodes);

  template <bool SideBySide>
  void prefetchMemoryNodes(const SweptNodes<SideBySide>& nodes, unsigned int i) const;

  bool staysWithJoinedNodes(const InfoNode& node) const { return m_joinedNodesStay && m_moduleMembers[node.index] > 1; }

  // Offer the modules that the node has links to, with the flow on those
  template <bool SideBySide>
  static void addLinkedModules(const SweptNodes<SideBySide>& nodes, const Edges& outEdges, const Edges& inEdges, VectorMap<Delta>& deltaFlow);

  static unsigned int numEdges(const Edges& outEdges, const Edges& inEdges) { return static_cast<unsigned int>((outEdges.end() - outEdges.begin()) + (inEdges.end() - inEdges.begin())); }

  // Offer the modules of random nodes
  void addRandomModules(unsigned int numRandomModules);

  // Offer modules that the node need not have a link to: its own, an empty one, and the noise
  // modules. Returns the flow between the node and its own module.
  Delta& addUnlinkedModules(const InfoNode& current, VectorMap<Delta>& deltaFlow) const;

  // Add what the objective counts beside the links: physical nodes that are shared, and teleportation
  void addFlowWithoutLinks(InfoNode& current, Delta& oldModuleDelta, VectorMap<Delta>& deltaFlow);

  // The best of the modules in m_deltaFlow for a node
  template <bool Factored>
  BestMove<Delta> findBestMove(InfoNode& current, Delta& oldModuleDelta);

  // Let the neighbours of a node that has moved be visited again. If the node left a single one
  // in its old module, that one moves along. Returns the number of nodes that did.
  template <bool Factored, bool SideBySide>
  unsigned int updateNeighbours(const SweptNodes<SideBySide>& nodes, Edges outEdges, Edges inEdges, unsigned int oldModule, unsigned int newModule);

  // Move the nodes to the module of the first one, and back again if that gains too little or the
  // codebook of the module gets longer than those of the nodes by maxCodebookIncrease
  bool mergeNodesIfShorter(Range<const unsigned int*> nodes, double maxCodebookIncrease);

  // Lossy map equation: a noise module pays off only above a critical size, so no sequence of
  // single moves starts one. Start it from the nodes that suit it best, if that shortens the code.
  bool startNoiseModule();

  // The active nodes that a noise module can hold, the most suited first
  std::vector<unsigned int> rankNodesForNoiseModule() const;

  // Move as many of the ranked nodes from the first as give the shortest code. Returns the number.
  std::size_t moveBestPrefix(const std::vector<unsigned int>& ranked, unsigned int noiseModule);

  // ------------------------------- Parallel sweep ------------------------------

  // What a thread proposes for a node. The deltas are taken when the sweep starts and hold as
  // long as no move has changed either module since.
  struct MoveProposal {
    enum Kind : std::uint8_t { none,
                               stay,
                               move };
    Kind kind = none;
    bool targetWasEmpty = false;
    unsigned int oldModule = 0;
    unsigned int newModule = 0;
    Delta oldDelta;
    Delta newDelta;
  };

  struct ThreadScratch {
    explicit ThreadScratch(unsigned int numModules) : deltaFlow(numModules) {}
    VectorMap<Delta> deltaFlow;
    std::vector<unsigned int> moduleEnumeration;
    std::vector<double> deltaCodelengths;
  };

  bool shouldSweepInParallel() const;

  // The same as sweep(), but the threads propose moves for all nodes before any is made
  unsigned int sweepInParallel();

  void drawRandomMoveTargets();
  void prepareThreads();
  void proposeMoves();
  void proposeMove(unsigned int visit, ThreadScratch& scratch);
  BestMove<Delta> findBestMoveInParallel(InfoNode& current, unsigned int nodeIndex, Delta& oldModuleDelta, ThreadScratch& scratch);

  // Make the moves proposed that still shorten the code, one after another. Returns the number.
  unsigned int commitMoves();

  // How the proposals fared, for the log
  struct CommitCounts {
    unsigned int numUntouched = 0; // Made as proposed, since neither module had changed
    unsigned int numInvalidTarget = 0;
    unsigned int numRejected = 0;
  };

  // Price the move again if an earlier one has changed either module. Returns whether it was made.
  bool commitMove(InfoNode& current, MoveProposal& proposal, CommitCounts& counts);

  void visitNeighboursOfMovedNodes();

  // ------------------------------- Consolidation -------------------------------

#if INFOMAP_CHECK_INVARIANTS
  // The nodes have to know their place in the network and the module they are listed in
  void checkActiveNodes() const;
#endif

  // The modules within each top module remember its place as their index
  void replaceTopModulesByTheirModules();

  // The place of each new module among the top modules, by module index
  std::vector<unsigned int> numberModules() const;

  // The place in the active network of the module with the most children, for each new module
  std::vector<unsigned int> findLargestNodes() const;

  // Put new tree nodes for the modules between the active nodes and their parents
  std::vector<InfoNode*> putModulesAboveNodes(std::vector<NodePtr> nodes);

  // Make each new module of the largest of the old ones in it, which takes over the children of
  // the others
  std::vector<InfoNode*> mergeIntoLargestNodes(std::vector<NodePtr>& nodes, const std::vector<unsigned int>& largestNodes);

  // Then give those the flow of the new modules, and delete the others
  void renewLargestNodes(const std::vector<unsigned int>& largestNodes);

  // Give back the memory of the module flows once the module nodes have them. It is as large as
  // the active network was, and the most memory is in use while the modules get their edges.
  void releaseModuleFlow();

  // ---------------------------------- Members ----------------------------------

  PartitionSearch& m_search;
  PartitionTree& m_tree;
  Objective& m_objective;
  Objective m_consolidatedObjective;

  // --- The modules ---
  std::vector<ModuleFlowData> m_moduleFlowData;
  std::vector<unsigned int> m_moduleMembers; // The number of active nodes in each
  std::vector<unsigned int> m_emptyModules;
  // Lossy map equation: modules offered to every node in the current sweep
  std::vector<unsigned int> m_noiseModules;

  // --- The nodes ---
  ActiveNodes m_nodes;
  // The layer of each active node and of each module, while the search stays within
  // the layers (PartitionTree::isWithinLayers), and empty otherwise
  std::vector<unsigned int> m_nodeLayer;
  std::vector<unsigned int> m_moduleLayer;
  // Whether a node that others have joined stays where it is in this sweep
  bool m_joinedNodesStay = false;

  // --- Scratch space, kept between the sweeps ---
  std::vector<unsigned int> m_visits; // The numbers of the nodes to visit, in order
  VectorMap<Delta> m_deltaFlow; // For each module that the visited node may move to
  std::vector<double> m_moveBounds; // of each move of the node visited
  // For the edges of leaf nodes that store none (PartitionTree::outEdges): one pair for the
  // node a sweep is at, one for a node moved to a given module
  EdgeScratch m_outEdgeScratch;
  EdgeScratch m_inEdgeScratch;
  EdgeScratch m_movedOutEdgeScratch;
  EdgeScratch m_movedInEdgeScratch;

  // --- Scratch space of the parallel sweeps ---
  unsigned int m_parallelSweep = 0; // The number of the current one, from 1
  std::vector<ThreadScratch> m_threadScratch;
  std::vector<MoveProposal> m_proposals; // For each active node
  std::vector<unsigned int> m_randomMoveTargets;
  std::vector<unsigned int> m_randomMoveTargetOffsets; // Where those of each visit start
  std::vector<unsigned int> m_movedNodes;
  std::vector<unsigned int> m_moduleTouchedSweep; // The last sweep that changed each module
};

} // namespace infomap

#endif // OPTIMIZER_FOR_H_
