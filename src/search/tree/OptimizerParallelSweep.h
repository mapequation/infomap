/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPTIMIZER_PARALLEL_SWEEP_H_
#define OPTIMIZER_PARALLEL_SWEEP_H_

#include "ActiveNodes.h"
#include "BestMove.h"
#include "OptimizerFor.h"
#include "../../core/InfoNode.h"
#include "../../objective/MapEquation.h"
#include "../../utils/FaultInjection.h"
#include "../../utils/Console.h"
#include "../../utils/Random.h"
#include "../../utils/Range.h"
#include "../../utils/infomath.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <limits>
#include <numeric>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

// Below this active network size the fixed costs of a parallel sweep (starting the threads,
// the proposals, and making the moves one after another) outweigh the work.
constexpr unsigned int minNetworkSizeForInnerParallelization = 10000;

template <typename Objective>
bool OptimizerFor<Objective>::shouldSweepInParallel() const
{
  if (!config().innerParallelization || !m_objective.supportsParallelMoves())
    return false;
  // The parallel sweep reads the edges the nodes store
  if (m_tree.haveVirtualLeafEdges())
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
  return m_search.activeNetwork().size() >= minNetworkSizeForInnerParallelization;
#else
  return false;
#endif
}

template <typename Objective>
unsigned int OptimizerFor<Objective>::sweepInParallel()
{
  ++m_parallelSweep;
  m_visits.resize(m_search.activeNetwork().size());
  m_search.random().getRandomizedIndexVector(m_visits);
  drawRandomMoveTargets();
  m_objective.collectNoiseModules(m_moduleFlowData, m_moduleMembers, m_noiseModules);

  proposeMoves();
  const unsigned int numMoved = commitMoves();
  relistEmptyModules();
  return numMoved;
}

template <typename Objective>
void OptimizerFor<Objective>::drawRandomMoveTargets()
{
  // Drawn before the threads start, which cannot share the random numbers of the search
  const auto& network = m_search.activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  const unsigned int numRandomMoves = std::min(config().numRandomMoves, numNodes);
  m_randomMoveTargets.clear();
  m_randomMoveTargetOffsets.assign(numNodes + 1, 0);
  if (numRandomMoves == 0)
    return;
  for (unsigned int i = 0; i < numNodes; ++i) {
    const InfoNode& current = *network[m_visits[i]];
    if (m_nodes.dirty[m_visits[i]] != 0 && !staysWithJoinedNodes(current) && current.degree() <= config().maxDegreeForRandomMoves) {
      for (unsigned int j = 0; j < numRandomMoves; ++j)
        m_randomMoveTargets.push_back(m_visits[m_search.random().randInt(0, numNodes - 1)]);
    }
    m_randomMoveTargetOffsets[i + 1] = static_cast<unsigned int>(m_randomMoveTargets.size());
  }
}

template <typename Objective>
void OptimizerFor<Objective>::prepareThreads()
{
#ifdef _OPENMP
  const auto numThreads = static_cast<std::size_t>(std::max(1, omp_get_max_threads()));
#else
  const std::size_t numThreads = 1;
#endif
  auto capacity = static_cast<unsigned int>(m_search.activeNetwork().size());
  if (!m_threadScratch.empty()) {
    const unsigned int oldCapacity = m_threadScratch.front().deltaFlow.capacity();
    if (m_threadScratch.size() >= numThreads && oldCapacity >= capacity)
      return;
    capacity = std::max(capacity, oldCapacity);
  }
  m_threadScratch.clear();
  for (std::size_t i = 0; i < numThreads; ++i)
    m_threadScratch.emplace_back(capacity);
}

template <typename Objective>
INFOMAP_HOT void OptimizerFor<Objective>::proposeMoves()
{
  prepareThreads();
  const auto numNodes = static_cast<unsigned int>(m_visits.size());
  m_proposals.assign(numNodes, MoveProposal());

  // No exception may leave the parallel region, so the first one is kept and thrown after it
  std::exception_ptr error;
#ifdef _OPENMP
#pragma omp parallel
#endif
  {
#ifdef _OPENMP
    const auto threadNum = static_cast<unsigned int>(omp_get_thread_num());
    if (threadNum == 0)
      m_search.recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#else
    const unsigned int threadNum = 0;
#endif
    ThreadScratch& scratch = m_threadScratch[threadNum];

    // The threads take the nodes in chunks as they get ready, since the nodes to visit lie
    // unevenly. Taking them one at a time would have the threads wait for each other.
#ifdef _OPENMP
#pragma omp for schedule(dynamic, 512)
#endif
    for (unsigned int i = 0; i < numNodes; ++i) {
      try {
        faultinjection::inject(faultinjection::Site::InnerParallelMoveLoop);
        // When the run is stopped, the threads skip the nodes that are left, and
        // sweepRepeatedly() throws
        if (!m_search.isInterruptRequested())
          proposeMove(i, scratch);
      } catch (...) {
#ifdef _OPENMP
#pragma omp critical(InfomapParallelMoveError)
#endif
        if (!error)
          error = std::current_exception();
      }
    }
  }
  if (error)
    std::rethrow_exception(error);
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline void OptimizerFor<Objective>::proposeMove(unsigned int visit, ThreadScratch& scratch)
{
  const auto& network = m_search.activeNetwork();
  const SweptNodes<false> nodes(network, m_nodes);
  nodes.prefetchVisits(m_visits, visit);
  const unsigned int nodeIndex = m_visits[visit];
  InfoNode& current = *network[nodeIndex];
  if ((!nodes.isDirty(nodeIndex) && m_noiseModules.empty()) || staysWithJoinedNodes(current))
    return;

  auto& deltaFlow = scratch.deltaFlow;
  deltaFlow.startRound();
  addLinkedModules(nodes, current.outEdges(), current.inEdges(), deltaFlow);
  for (const auto target : rowOf(m_randomMoveTargets, m_randomMoveTargetOffsets, visit)) {
    const unsigned int module = network[target]->index;
    deltaFlow.add(module, Delta(module));
  }
  Delta& oldModuleDelta = addUnlinkedModules(current, deltaFlow);
  addFlowWithoutLinks(current, oldModuleDelta, deltaFlow);

  auto best = findBestMoveInParallel(current, nodeIndex, oldModuleDelta, scratch);
  MoveProposal& proposal = m_proposals[nodeIndex];
  if (best.module() == current.index) {
    proposal.kind = MoveProposal::stay;
    return;
  }
  proposal.kind = MoveProposal::move;
  proposal.targetWasEmpty = m_moduleMembers[best.module()] == 0;
  proposal.oldModule = current.index;
  proposal.newModule = best.module();
  proposal.oldDelta = oldModuleDelta;
  proposal.newDelta = best.delta();
}

template <typename Objective>
INFOMAP_ALWAYS_INLINE inline auto OptimizerFor<Objective>::findBestMoveInParallel(InfoNode& current, unsigned int nodeIndex, Delta& oldModuleDelta, ThreadScratch& scratch) -> BestMove<Delta>
{
  Delta* const moves = scratch.deltaFlow.values();
  const unsigned int numMoves = scratch.deltaFlow.size();
  const double minImprovement = config().minimumSingleNodeCodelengthImprovement;

  // Price the moves, and find the two smallest changes of the codelength, with no move as 0
  const OldSideTerms oldSide = m_objective.hoistOldSide(current, oldModuleDelta, m_moduleFlowData);
  auto& deltaCodelengths = scratch.deltaCodelengths;
  deltaCodelengths.assign(numMoves, 0.0);
  double least = 0.0;
  double secondLeast = std::numeric_limits<double>::infinity();
  for (unsigned int j = 0; j < numMoves; ++j) {
    if (moves[j].module == current.index)
      continue;
    const double delta = deltaCodelengthUnlessWorse(least, current, oldModuleDelta, oldSide, moves[j]);
    deltaCodelengths[j] = delta;
    secondLeast = std::min(secondLeast, std::max(least, delta));
    least = std::min(least, delta);
  }

  // The order of the modules decides only between moves that are about equally good, so a
  // clear best move needs none. Otherwise it is random, from a seed of the node and the
  // sweep, so that the threads do not share random numbers. Seeding costs more than most visits.
  auto& order = scratch.moduleEnumeration;
  order.resize(numMoves);
  std::iota(order.begin(), order.end(), 0u);
  if (!(secondLeast > least + 2 * minImprovement)) {
    Random random(static_cast<unsigned int>(config().seedToRandomNumberGenerator)
                  + 0x9e3779b9u * (nodeIndex + 1u)
                  + 0x85ebca6bu * m_parallelSweep);
    random.getRandomizedIndexVector(order);
  }

  BestMove<Delta> best(oldModuleDelta, minImprovement);
  for (const unsigned int j : order) {
    if (moves[j].module != current.index)
      best.weigh(moves[j], deltaCodelengths[j]);
  }
  best.preferStrongestConnection();
  return best;
}

template <typename Objective>
unsigned int OptimizerFor<Objective>::commitMoves()
{
  const auto& network = m_search.activeNetwork();
  if (m_moduleTouchedSweep.size() < network.size())
    m_moduleTouchedSweep.resize(network.size(), 0);

  m_movedNodes.clear();
  CommitCounts counts;
  for (const unsigned int nodeIndex : m_visits) {
    MoveProposal& proposal = m_proposals[nodeIndex];
    if (proposal.kind == MoveProposal::stay)
      m_nodes.dirty[nodeIndex] = 0;
    else if (proposal.kind == MoveProposal::move && commitMove(*network[nodeIndex], proposal, counts))
      m_movedNodes.push_back(nodeIndex);
  }
  // When every node that stays has been marked as settled
  visitNeighboursOfMovedNodes();

  const auto numMoved = static_cast<unsigned int>(m_movedNodes.size());
  const unsigned int numProposals = numMoved + counts.numInvalidTarget + counts.numRejected;
  Console::detail(3, "parallel sweep: {} proposals, {} accepted ({} without a recheck), {} with an invalid target, {} rejected by the recheck", numProposals, numMoved, counts.numUntouched, counts.numInvalidTarget, counts.numRejected);
  return numMoved;
}

template <typename Objective>
bool OptimizerFor<Objective>::commitMove(InfoNode& current, MoveProposal& proposal, CommitCounts& counts)
{
  const auto isTouched = [&](unsigned int module) { return m_moduleTouchedSweep[module] == m_parallelSweep; };
  if (!isTouched(proposal.oldModule) && !isTouched(proposal.newModule)) {
    ++counts.numUntouched;
#if INFOMAP_CHECK_INVARIANTS
    // The moves made before this one can have changed the total enter flow and the number of
    // modules, so the change to check is the one from the same flow now
    makeMove(current, proposal.oldDelta, proposal.newDelta, getDeltaCodelength(current, proposal.oldDelta, proposal.newDelta), "a parallel move");
#else
    makeMove(current, proposal.oldDelta, proposal.newDelta);
#endif
  } else {
    const bool isValid = proposal.targetWasEmpty
        ? m_moduleMembers[proposal.oldModule] > 1 && m_moduleMembers[proposal.newModule] == 0
        : m_moduleMembers[proposal.newModule] > 0;
    if (!isValid) {
      ++counts.numInvalidTarget;
      return false;
    }
    Delta oldModuleDelta(proposal.oldModule);
    Delta newModuleDelta(proposal.newModule);
    addDeltaFlow(current, oldModuleDelta, newModuleDelta);
    const double deltaCodelength = getDeltaCodelength(current, oldModuleDelta, newModuleDelta);
    if (deltaCodelength >= -config().minimumSingleNodeCodelengthImprovement) {
      ++counts.numRejected;
      return false;
    }
    makeMove(current, oldModuleDelta, newModuleDelta, deltaCodelength, "a parallel move priced again");
  }
  m_moduleTouchedSweep[proposal.oldModule] = m_parallelSweep;
  m_moduleTouchedSweep[proposal.newModule] = m_parallelSweep;
  return true;
}

template <typename Objective>
void OptimizerFor<Objective>::visitNeighboursOfMovedNodes()
{
  const auto& network = m_search.activeNetwork();
  for (const unsigned int nodeIndex : m_movedNodes) {
    for (const auto& e : network[nodeIndex]->outEdges())
      m_nodes.dirty[e.neighbour] = 1;
    for (const auto& e : network[nodeIndex]->inEdges())
      m_nodes.dirty[e.neighbour] = 1;
  }
}

} // namespace infomap

#endif // OPTIMIZER_PARALLEL_SWEEP_H_
