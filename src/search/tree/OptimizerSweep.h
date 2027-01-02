/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPTIMIZER_SWEEP_H_
#define OPTIMIZER_SWEEP_H_

#include "ActiveNodes.h"
#include "BestMove.h"
#include "Optimizer.h"
#include "OptimizerFor.h"
#include "../../core/FlowData.h"
#include "../../core/InfoNode.h"
#include "../../objective/MapEquation.h"
#include "../../utils/Log.h"
#include "../../utils/Range.h"
#include "../../utils/VectorMap.h"
#include "../../utils/infomath.h"
#if INFOMAP_CHECK_INVARIANTS
#include "../SearchObserver.h"
#include "../../utils/InfomapError.h"
#include "../../utils/format.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

namespace infomap {

template <typename Objective>
unsigned int OptimizerFor<Objective>::optimizeActiveNetwork(const SweepRules& rules)
{
  unsigned int numEffectiveSweeps = sweepRepeatedly(rules);
  // Sweep again to adjust the nodes in and around the noise module
  if (rules.mayStartNoiseModule && startNoiseModule())
    numEffectiveSweeps += 1 + sweepRepeatedly(rules);
  return numEffectiveSweeps;
}

template <typename Objective>
unsigned int OptimizerFor<Objective>::sweepRepeatedly(const SweepRules& rules)
{
  unsigned int numSweeps = 0;
  do {
    // Between the sweeps, so that an interruption is never thrown out of a parallel region
    m_search.pollInterrupt();
    const double oldCodelength = m_objective.getCodelength();
    m_joinedNodesStay = rules.joinedNodesAlwaysStay || (rules.joinedNodesStayAtFirst && numSweeps == 0);
    const unsigned int numMoved = shouldSweepInParallel() ? sweepInParallel() : sweep();
    if (numMoved == 0 || m_objective.getCodelength() >= oldCodelength - config().minimumCodelengthImprovement)
      break;
    ++numSweeps;
  } while (numSweeps != rules.maxSweeps);
  return numSweeps;
}

template <typename Objective>
unsigned int OptimizerFor<Objective>::sweep()
{
  if (m_tree.haveVirtualLeafEdges())
    return sweepNodesWhereTheyAre<true>();
  return sweepNodesWhereTheyAre<false>();
}

template <typename Objective>
template <bool Factored>
unsigned int OptimizerFor<Objective>::sweepNodesWhereTheyAre()
{
  return m_nodes.areSideBySide ? sweepFor<Factored, true>() : sweepFor<Factored, false>();
}

template <typename Objective>
template <bool Factored, bool SideBySide>
INFOMAP_HOT unsigned int OptimizerFor<Objective>::sweepFor()
{
  const auto& network = m_search.activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  const SweptNodes<SideBySide> nodes(network, m_nodes);

  m_objective.collectNoiseModules(m_moduleFlowData, m_moduleMembers, m_noiseModules);
  const bool haveNoiseModules = !m_noiseModules.empty();

  listNodesToVisit(nodes);
  m_search.random().shuffle(m_visits);

  if (m_deltaFlow.capacity() < numNodes)
    m_deltaFlow = VectorMap<Delta>(numNodes);

  const auto numVisits = static_cast<unsigned int>(m_visits.size());
  const unsigned int numRandomMoves = std::min(config().numRandomMoves, numNodes);
  unsigned int numMoved = 0;

  for (unsigned int i = 0; i < numVisits; ++i) {
    nodes.prefetchVisits(m_visits, i);
    prefetchMemoryNodes(nodes, i);

    const unsigned int number = m_visits[i];
    InfoNode& current = nodes.at(number);

    // Moving another node can have taken this one along
    if (!nodes.isDirty(number) && !haveNoiseModules)
      continue;
    if (staysWithJoinedNodes(current))
      continue;

    // Edges made on demand stay in the scratch space, where they are read again if the node moves
    Edges outEdges = Factored ? m_tree.outEdges(current, m_outEdgeScratch) : current.outEdges();
    Edges inEdges = Factored ? m_tree.inEdges(current, m_inEdgeScratch) : current.inEdges();

    m_deltaFlow.startRound();
    addLinkedModules(nodes, outEdges, inEdges, m_deltaFlow);
    if (numRandomMoves > 0 && numEdges(outEdges, inEdges) <= config().maxDegreeForRandomMoves)
      addRandomModules(numRandomMoves);
    Delta& oldModuleDelta = addUnlinkedModules(current, m_deltaFlow);
    addFlowWithoutLinks(current, oldModuleDelta, m_deltaFlow);

    auto best = findBestMove<Factored>(current, oldModuleDelta);
    if (best.module() == current.index) {
      nodes.setDirty(number, false);
      continue;
    }

    const unsigned int oldModule = current.index;
    updateEmptyModules(oldModule, best.module());
    makeMove(current, oldModuleDelta, best.delta(), best.deltaCodelength(), "a sweep");
    // An empty module takes the layer of the node that moves into it
    if (Factored && !m_nodeLayer.empty())
      m_moduleLayer[best.module()] = m_nodeLayer[current.number];
    numMoved += 1 + updateNeighbours<Factored>(nodes, outEdges, inEdges, oldModule, best.module());
  }
  return numMoved;
}

template <typename Objective>
template <bool SideBySide>
void OptimizerFor<Objective>::listNodesToVisit(const SweptNodes<SideBySide>& nodes)
{
  // A noise module can become attractive to a node none of whose neighbours moved
  const bool visitAll = !m_noiseModules.empty();
  const auto numNodes = static_cast<unsigned int>(m_search.activeNetwork().size());
  m_visits.clear();
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (visitAll || nodes.isDirty(i))
      m_visits.push_back(i);
  }
}

template <typename Objective>
template <bool SideBySide>
INFOMAP_ALWAYS_INLINE inline void OptimizerFor<Objective>::prefetchMemoryNodes(const SweptNodes<SideBySide>& nodes, unsigned int i) const
{
  if (i + 12 >= m_visits.size())
    return;
  const auto prefetch = [&](unsigned int visit, unsigned int step) {
    if (nodes.isDirty(m_visits[visit]))
      m_objective.prefetchMemoryContributions(nodes.at(m_visits[visit]), step);
  };
  prefetch(i + 9, 0);
  prefetch(i + 6, 1);
  prefetch(i + 3, 2);
}

template <typename Objective>
template <bool SideBySide>
INFOMAP_ALWAYS_INLINE inline void OptimizerFor<Objective>::addLinkedModules(const SweptNodes<SideBySide>& nodes, const Edges& outEdges, const Edges& inEdges, VectorMap<Delta>& deltaFlow)
{
  for (const auto& e : outEdges) {
    const unsigned int module = nodes.moduleOf(e.neighbour);
    deltaFlow.add(module, Delta(module, ExitFlow { e.flow() }));
  }
  for (const auto& e : inEdges) {
    const unsigned int module = nodes.moduleOf(e.neighbour);
    deltaFlow.add(module, Delta(module, EnterFlow { e.flow() }));
  }
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline void OptimizerFor<Objective>::addRandomModules(unsigned int numRandomModules)
{
  const auto& network = m_search.activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  for (unsigned int j = 0; j < numRandomModules; ++j) {
    const unsigned int module = network[m_search.random().randInt(0, numNodes - 1)]->index;
    m_deltaFlow.add(module, Delta(module));
  }
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline auto OptimizerFor<Objective>::addUnlinkedModules(const InfoNode& current, VectorMap<Delta>& deltaFlow) const -> Delta&
{
  for (const unsigned int noiseModule : m_noiseModules) {
    if (m_moduleMembers[noiseModule] > 0)
      deltaFlow.add(noiseModule, Delta(noiseModule));
  }

  deltaFlow.add(current.index, Delta(current.index));
  Delta& oldModuleDelta = deltaFlow[current.index];

  // A node that is alone would only change one empty module for another
  if (m_moduleMembers[current.index] > 1 && !m_emptyModules.empty())
    deltaFlow.add(m_emptyModules.back(), Delta(m_emptyModules.back()));
  return oldModuleDelta;
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline void OptimizerFor<Objective>::addFlowWithoutLinks(InfoNode& current, Delta& oldModuleDelta, VectorMap<Delta>& deltaFlow)
{
  m_objective.addMemoryContributions(current, oldModuleDelta, deltaFlow);
  m_objective.addTeleportationFlow(current, m_moduleFlowData, deltaFlow);
}

template <typename Objective>
template <bool Factored>
INFOMAP_ALWAYS_INLINE inline auto OptimizerFor<Objective>::findBestMove(InfoNode& current, Delta& oldModuleDelta) -> BestMove<Delta>
{
  Delta* const moves = m_deltaFlow.values();
  const unsigned int numMoves = m_deltaFlow.size();

  // The terms of the old module are the same for every move
  const OldSideTerms oldSide = m_objective.hoistOldSide(current, oldModuleDelta, m_moduleFlowData);

  // Bound the moves two at a time in vector registers. Below about six moves, filling the
  // registers takes as long as that saves.
  const bool haveBounds = numMoves >= 6 && m_objective.boundsDeltaCodelength();
  if (haveBounds) {
    if (m_moveBounds.size() < numMoves + 1)
      m_moveBounds.resize(2 * numMoves + 1);
    m_objective.lowerBoundsOfDeltaCodelength(oldModuleDelta, oldSide, moves, numMoves, m_moduleFlowData, m_moduleMembers, m_moveBounds.data());
  }

  // Within the layers, a module of another layer is no candidate. The node has no edge
  // to one here, but its physical node can be in one.
  const bool withinLayers = Factored && !m_nodeLayer.empty();
  const unsigned int currentLayer = withinLayers ? m_nodeLayer[current.number] : 0;

  BestMove<Delta> best(oldModuleDelta, config().minimumSingleNodeCodelengthImprovement);
  // Start at a random module. The order only decides between moves that are equally good.
  unsigned int i = m_search.random().randInt(0, numMoves - 1);
  for (unsigned int k = 0; k < numMoves; ++k, i = i + 1 < numMoves ? i + 1 : 0) {
    Delta& move = moves[i];
    if (move.module == current.index)
      continue;
    if (withinLayers && m_moduleMembers[move.module] != 0 && m_moduleLayer[move.module] != currentLayer)
      continue;
    best.weigh(move, haveBounds ? deltaCodelengthUnlessWorse(m_moveBounds[i], best.deltaCodelength(), current, oldModuleDelta, oldSide, move) : deltaCodelengthUnlessWorse(best.deltaCodelength(), current, oldModuleDelta, oldSide, move));
  }
  best.preferStrongestConnection();
  return best;
}

template <typename Objective>
template <bool Factored, bool SideBySide>
INFOMAP_ALWAYS_INLINE inline unsigned int OptimizerFor<Objective>::updateNeighbours(const SweptNodes<SideBySide>& nodes, Edges outEdges, Edges inEdges, unsigned int oldModule, unsigned int newModule)
{
  unsigned int nodeInOldModule = 0;
  unsigned int numLinksToOldModule = 0;
  const auto visitAgain = [&](Edges& edges) {
    for (const auto& e : edges) {
      nodes.setDirty(e.neighbour, true);
      if (nodes.moduleOf(e.neighbour) == oldModule) {
        nodeInOldModule = e.neighbour;
        ++numLinksToOldModule;
      }
    }
  };
  visitAgain(outEdges);
  visitAgain(inEdges);
  if (numLinksToOldModule != 1 || m_moduleMembers[oldModule] != 1)
    return 0;

  InfoNode& last = nodes.at(nodeInOldModule);
  moveNodeToModule(last, newModule);
  if ((Factored ? m_tree.degree(last) : last.degree()) > 1) {
    for (const auto& e : Factored ? m_tree.outEdges(last, m_movedOutEdgeScratch) : last.outEdges())
      nodes.setDirty(e.neighbour, true);
    for (const auto& e : Factored ? m_tree.inEdges(last, m_movedInEdgeScratch) : last.inEdges())
      nodes.setDirty(e.neighbour, true);
  }
  return 1;
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline double OptimizerFor<Objective>::deltaCodelengthUnlessWorse(double bestDeltaCodelength, InfoNode& current, Delta& oldModuleDelta, const OldSideTerms& oldSide, Delta& newModuleDelta)
{
  if (m_objective.boundsDeltaCodelength())
    return deltaCodelengthUnlessWorse(m_objective.lowerBoundOfDeltaCodelength(oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers), bestDeltaCodelength, current, oldModuleDelta, oldSide, newModuleDelta);
  const double deltaCodelength = m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
#if INFOMAP_CHECK_INVARIANTS
  observeMove(current, newModuleDelta.module, deltaCodelength);
#endif
  return deltaCodelength;
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline double OptimizerFor<Objective>::deltaCodelengthUnlessWorse(double bound, double bestDeltaCodelength, InfoNode& current, Delta& oldModuleDelta, const OldSideTerms& oldSide, Delta& newModuleDelta)
{
  // Far above the rounding of the bound and of the exact change
  constexpr double roundingMargin = 1e-13;
#if INFOMAP_CHECK_INVARIANTS
  const double deltaCodelength = m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
  if (bound > deltaCodelength + 0.1 * roundingMargin)
    throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("A move changes the codelength by {:.17g}, below its lower bound {:.17g}"), deltaCodelength, bound));
  observeMove(current, newModuleDelta.module, deltaCodelength);
#endif
  if (bound > bestDeltaCodelength + config().minimumSingleNodeCodelengthImprovement + roundingMargin)
    return std::numeric_limits<double>::infinity();
  return m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline void OptimizerFor<Objective>::makeMove(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta)
{
  m_objective.updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, m_moduleFlowData, m_moduleMembers);
  m_moduleMembers[oldModuleDelta.module] -= 1;
  m_moduleMembers[newModuleDelta.module] += 1;
  current.index = newModuleDelta.module;
  m_nodes.module[current.number] = newModuleDelta.module;
#if INFOMAP_CHECK_INVARIANTS
  observePartition();
#endif
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline void OptimizerFor<Objective>::makeMove(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta, double predictedDelta, const char* where)
{
#if INFOMAP_CHECK_INVARIANTS
  const double codelengthBefore = m_objective.getCodelength();
  makeMove(current, oldModuleDelta, newModuleDelta);
  checkMoveDelta(predictedDelta, codelengthBefore, where);
#else
  (void)predictedDelta;
  (void)where;
  makeMove(current, oldModuleDelta, newModuleDelta);
#endif
}

template <typename Objective>
inline void OptimizerFor<Objective>::updateEmptyModules(unsigned int oldModule, unsigned int newModule)
{
  // Only the last of the empty modules is offered to the nodes
  if (m_moduleMembers[newModule] == 0)
    m_emptyModules.pop_back();
  if (m_moduleMembers[oldModule] == 1)
    m_emptyModules.push_back(oldModule);
}

template <typename Objective>
void OptimizerFor<Objective>::moveNodeToModule(InfoNode& current, unsigned int newModule)
{
  if (newModule == current.index)
    return;
  Delta oldModuleDelta(current.index);
  Delta newModuleDelta(newModule);
  addDeltaFlow(current, oldModuleDelta, newModuleDelta);
  updateEmptyModules(current.index, newModule);
  makeMove(current, oldModuleDelta, newModuleDelta);
}

template <typename Objective>
void OptimizerFor<Objective>::addDeltaFlow(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta)
{
  // Kept apart from the deltas, which the compiler would read and write for every link
  const unsigned int oldModule = oldModuleDelta.module;
  const unsigned int newModule = newModuleDelta.module;
  double exitOld = 0.0, exitNew = 0.0, enterOld = 0.0, enterNew = 0.0;
  for (const auto& e : m_tree.outEdges(current, m_movedOutEdgeScratch)) {
    const unsigned int otherModule = m_nodes.module[e.neighbour];
    if (otherModule == oldModule)
      exitOld += e.flow();
    else if (otherModule == newModule)
      exitNew += e.flow();
  }
  for (const auto& e : m_tree.inEdges(current, m_movedInEdgeScratch)) {
    const unsigned int otherModule = m_nodes.module[e.neighbour];
    if (otherModule == oldModule)
      enterOld += e.flow();
    else if (otherModule == newModule)
      enterNew += e.flow();
  }
  oldModuleDelta.deltaExit += exitOld;
  oldModuleDelta.deltaEnter += enterOld;
  newModuleDelta.deltaExit += exitNew;
  newModuleDelta.deltaEnter += enterNew;
  m_objective.addMemoryContributions(current, oldModuleDelta, newModuleDelta);
  m_objective.addTeleportationFlow(current, m_moduleFlowData, oldModuleDelta, newModuleDelta);
}

template <typename Objective>
double OptimizerFor<Objective>::getDeltaCodelength(InfoNode& current, Delta& oldModuleDelta, Delta& newModuleDelta)
{
  const OldSideTerms oldSide = m_objective.hoistOldSide(current, oldModuleDelta, m_moduleFlowData);
  return m_objective.getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, m_moduleFlowData, m_moduleMembers);
}

template <typename Objective>
void OptimizerFor<Objective>::moveActiveNodesToPredefinedModules(const std::vector<unsigned int>& modules)
{
  const auto& network = m_search.activeNetwork();
  if (modules.size() != network.size())
    throw std::length_error("Size of predefined modules differ from size of active network.");

  for (std::size_t i = 0; i < network.size(); ++i)
    moveNodeToModule(*network[i], modules[i]);

  // A predefined move can enter any empty module, not only the last one listed
  relistEmptyModules();
}

// The numbers of the nodes of each group, in ascending order
struct NodesOfGroups {
  std::vector<unsigned int> nodes; // Group by group
  std::vector<unsigned int> start; // Where those of each group start
};

// Of as many groups as there are nodes. Some can be empty.
inline NodesOfGroups listNodesOfGroups(const std::vector<unsigned int>& groups)
{
  const auto numNodes = static_cast<unsigned int>(groups.size());
  NodesOfGroups list;
  list.start.assign(numNodes + 1, 0);
  for (const unsigned int group : groups)
    ++list.start[group + 1];
  std::partial_sum(list.start.begin(), list.start.end(), list.start.begin());

  list.nodes.resize(numNodes);
  std::vector<unsigned int> next(list.start.begin(), list.start.end() - 1);
  for (unsigned int i = 0; i < numNodes; ++i)
    list.nodes[next[groups[i]]++] = i;
  return list;
}

template <typename Objective>
unsigned int OptimizerFor<Objective>::mergeActiveNodeGroups(const std::vector<unsigned int>& groups, const std::vector<double>* maxCodebookIncrease)
{
  if (groups.size() != m_search.activeNetwork().size())
    throw std::length_error("Size of groups differ from size of active network.");

  const NodesOfGroups list = listNodesOfGroups(groups);
  unsigned int numMerged = 0;
  for (std::size_t group = 0; group < groups.size(); ++group) {
    const auto nodes = rowOf(list.nodes, list.start, group);
    if (nodes.end() - nodes.begin() < 2)
      continue;
    if (mergeNodesIfShorter(nodes, maxCodebookIncrease == nullptr ? std::numeric_limits<double>::infinity() : (*maxCodebookIncrease)[group]))
      ++numMerged;
  }
  return numMerged;
}

template <typename Objective>
bool OptimizerFor<Objective>::mergeNodesIfShorter(Range<const unsigned int*> nodes, double maxCodebookIncrease)
{
  const auto& network = m_search.activeNetwork();
  const unsigned int* const first = nodes.begin();
  const double codelengthBefore = m_objective.getCodelength();
  const double indexCodelengthBefore = m_objective.getIndexCodelength();
  for (const unsigned int* node = first + 1; node != nodes.end(); ++node)
    moveNodeToModule(*network[*node], *first);

  const double deltaCodelength = m_objective.getCodelength() - codelengthBefore;
  const double deltaIndexCodelength = m_objective.getIndexCodelength() - indexCodelengthBefore;
  if (deltaCodelength < -config().minimumCodelengthImprovement && deltaCodelength - deltaIndexCodelength < maxCodebookIncrease)
    return true;

  // Each node started alone in the module of its own index. Undo in reverse order
  // (keeps m_emptyModules consistent).
  for (const unsigned int* node = nodes.end(); --node != first;)
    moveNodeToModule(*network[*node], *node);
  return false;
}

template <typename Objective>
std::vector<unsigned int> OptimizerFor<Objective>::rankNodesForNoiseModule() const
{
  const auto& network = m_search.activeNetwork();
  std::vector<std::pair<double, unsigned int>> ranked;
  ranked.reserve(network.size());
  for (unsigned int i = 0; i < network.size(); ++i) {
    // Infinite if the node suits no noise module, or the objective has none
    const double rank = m_objective.noiseRank(*network[i]);
    if (std::isfinite(rank))
      ranked.emplace_back(-rank, i);
  }
  std::sort(ranked.begin(), ranked.end());

  std::vector<unsigned int> nodes;
  nodes.reserve(ranked.size());
  for (const auto& node : ranked)
    nodes.push_back(node.second);
  return nodes;
}

template <typename Objective>
bool OptimizerFor<Objective>::startNoiseModule()
{
  const auto& network = m_search.activeNetwork();
  if (network.size() < 3 || m_emptyModules.empty())
    return false;
  auto ranked = rankNodesForNoiseModule();
  if (ranked.size() < 2)
    return false;
  // Never the whole network
  ranked.resize(std::min(ranked.size(), network.size() - 1));

  const double startCodelength = m_objective.getCodelength();
  const std::size_t numMoved = moveBestPrefix(ranked, m_emptyModules.back());
  Log::print(4, "Noise seed: kept {} of {} ranked nodes, codelength {} -> {}\n", numMoved, ranked.size(), startCodelength, m_objective.getCodelength());
  if (numMoved == 0)
    return false;

  setNodesToVisit(std::vector<bool>(network.size(), true));
  return true;
}

template <typename Objective>
std::size_t OptimizerFor<Objective>::moveBestPrefix(const std::vector<unsigned int>& ranked, unsigned int noiseModule)
{
  // Move all of them one by one and remember the prefix with the lowest codelength. The
  // codelength first rises, since a small noise module costs more in module switches than it
  // saves in node names.
  const auto& network = m_search.activeNetwork();
  double bestCodelength = m_objective.getCodelength();
  std::size_t bestCount = 0;
  std::vector<unsigned int> oldModules(ranked.size());
  for (std::size_t k = 0; k < ranked.size(); ++k) {
    InfoNode& node = *network[ranked[k]];
    oldModules[k] = node.index;
    moveNodeToModule(node, noiseModule);
    if (m_objective.getCodelength() < bestCodelength - config().minimumCodelengthImprovement) {
      bestCodelength = m_objective.getCodelength();
      bestCount = k + 1;
    }
  }
  // Undo in reverse order beyond the best prefix (keeps m_emptyModules consistent)
  for (std::size_t k = ranked.size(); k-- > bestCount;)
    moveNodeToModule(*network[ranked[k]], oldModules[k]);
  return bestCount;
}

#if INFOMAP_CHECK_INVARIANTS
template <typename Objective>
void OptimizerFor<Objective>::observeMove(const InfoNode& node, unsigned int newModule, double deltaCodelength) const
{
  if (SearchObserver* observer = SearchObserver::current())
    observer->pricedMove(m_tree, m_search.activeNetwork(), node, newModule, deltaCodelength);
}

template <typename Objective>
void OptimizerFor<Objective>::observePartition() const
{
  if (SearchObserver* observer = SearchObserver::current())
    observer->pricedPartition(m_tree, m_search.activeNetwork());
}

template <typename Objective>
void OptimizerFor<Objective>::checkMoveDelta(double predictedDelta, double codelengthBefore, const char* where) const
{
  // The codelength is a difference of running plogp sums, so the rounding of one update scales
  // with the codelength and, through the enter and exit flow, with the Markov time.
  constexpr double tolerance = 1e-9;
  const double actualDelta = m_objective.getCodelength() - codelengthBefore;
  const double scale = std::max({ 1.0, std::abs(codelengthBefore), m_tree.rateScale() });
  if (std::abs(actualDelta - predictedDelta) > tolerance * scale)
    throw InfomapError(ExitCode::InternalError,
                       fmt::format(FMT_STRING("Move invariant violated in {}{}: the move was chosen on a codelength change of {:.12g} "
                                              "but changed the codelength by {:.12g}. This is a bug in Infomap."),
                                   where,
                                   m_search.isMainSearch() ? "" : " in a sub-partition",
                                   predictedDelta,
                                   actualDelta));
}
#endif

} // namespace infomap

#endif // OPTIMIZER_SWEEP_H_
