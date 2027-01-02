/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarMoveLoop.h"
#include "ColumnarProblem.h"
#include "LeafPartition.h"
#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../../objective/columnar/ColumnarMapEquation.h"
#include "../../utils/FaultInjection.h"
#include "../../utils/infomath.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <numeric>
#include <random>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {

  constexpr double minMoveImprovement = 1e-16; // What a single move has to gain

  // How many visits ahead the links of a unit are fetched. The order is random, so on a network
  // larger than the cache a visit starts with a wait for them.
  constexpr int prefetchDistance = 4;

  // The units that are looked at side by side are so many that about this share has to be looked at
  // again because a neighbour moved
  constexpr double maxShareAgain = 0.125;
  // For fewer units it does not pay to start the threads
  constexpr int minRoundSize = 128;

  template <typename T>
  INFOMAP_ALWAYS_INLINE inline void prefetchRow(const IdVector<T>& values, const IdVector<int>& start, int row)
  {
    constexpr std::ptrdiff_t valuesPerCacheLine = 64 / sizeof(T);
    const T* const last = values.data() + start[row + 1];
    for (const T* value = values.data() + start[row]; value < last; value += valuesPerCacheLine)
      INFOMAP_PREFETCH(value);
  }

  // One run of the loop. The flow model is a template argument as the teleportation is asked for
  // once for each candidate, which is where the time goes. So is `HasPartners`, whether units
  // without links are offered modules, which few runs need.
  template <TeleportKind Teleport, bool HasPartners>
  class MoveLoopRun {
  public:
    using Scratch = ColumnarMoveLoop::Scratch;

    MoveLoopRun(ModulePartition& partition, const ColumnarLevel& units, const IdVector<ColumnarCorrection*>& corrections, const ColumnarProblem& problem, const MoveLoopOptions& options, IdVector<Scratch>& scratch)
        : m_partition(partition),
          m_units(units),
          m_corrections(corrections),
          m_problem(problem),
          m_options(options),
          m_scratch(scratch),
          m_asksCorrections(options.asksCorrections && std::any_of(corrections.begin(), corrections.end(), [](const auto* c) { return c->proposesMoveTargets(); })),
          m_order(units.n),
          m_isDirty(units.n, 1)
    {
      std::iota(m_order.begin(), m_order.end(), 0);
#ifdef _OPENMP
      // The other threads are busy when trials run in parallel
      if (problem.run().pricesAhead && !omp_in_parallel())
        m_numThreads = std::max(1, omp_get_max_threads());
#endif
      if (m_scratch.size() < static_cast<std::size_t>(m_numThreads))
        m_scratch.resize(m_numThreads);
      m_scratch[0].candidates.fit(units.n);
    }

    double run()
    {
      for (auto* correction : m_corrections)
        m_correctionSum += correction->initMoveLoop(m_partition.modules(), m_units.n);
      std::mt19937_64 random(m_problem.seed() + 0x9e3779b97f4a7c15ULL * static_cast<unsigned long long>(m_units.n));
      m_roundSize = roundSizeFor(1.0);
      double codelength = m_partition.codelength() + m_correctionSum;
      for (unsigned int sweep = 0; sweep != m_options.maxSweeps; ++sweep) {
        m_problem.pollInterrupt();
        std::shuffle(m_order.begin(), m_order.end(), random);
        const bool anyMoved = sweepUnits();
        const double newCodelength = m_partition.codelength() + m_correctionSum;
        if (!anyMoved || newCodelength >= codelength - minImprovement)
          break;
        codelength = newCodelength;
      }
      return m_correctionSum;
    }

  private:
    // The module that a unit prefers, which is its own if it stays, and the flow of the links to
    // the rest of its own module and to that one
    struct Proposal {
      int module;
      double linkFlowToOwn, linkFlowToNew;
    };

    enum class Outcome : std::uint8_t { stays,
                                        moved,
                                        outdated };

    bool sweepUnits()
    {
      bool anyMoved = false;
      for (int next = 0; next < m_units.n;) {
        int visited = 1, moved = 0;
        if (m_roundSize == 1) {
          const int place = next++;
          prefetchVisit(place + prefetchDistance);
          if (!m_isDirty[m_order[place]])
            continue;
          moved = visit(place) == Outcome::moved ? 1 : 0;
        } else {
          next = startRound(next);
          visited = static_cast<int>(m_round.size());
          proposeRound();
          moved = settleRound();
        }
        anyMoved = anyMoved || moved > 0;
        m_numVisited += visited;
        m_numMoved += moved;
        if (m_numVisited >= minRoundSize) {
          m_roundSize = roundSizeFor(static_cast<double>(std::max(1, m_numMoved)) / m_numVisited);
          m_numVisited = m_numMoved = 0;
        }
      }
      return anyMoved;
    }

    // One unit

    Outcome visit(int place)
    {
      const int unit = m_order[place];
      prepareCorrections(unit);
      const Proposal proposal = propose(place, m_scratch[0]);
      if (proposal.module == m_partition.moduleOf(unit))
        return stay(unit);
      return move(moveOf(unit, proposal), m_scratch[0]);
    }

    void prepareCorrections(int unit)
    {
      if (m_asksCorrections)
        for (auto* correction : m_corrections)
          correction->prepareMoveTargets(unit, m_partition.modules());
    }

    // The best module for a unit. Changes only the scratch, so that several threads can do it.
    Proposal propose(int place, Scratch& scratch) const
    {
      gatherCandidates(place, scratch);
      return bestMove(m_order[place], scratch);
    }

    void gatherCandidates(int place, Scratch& scratch) const
    {
      const int unit = m_order[place];
      MoveCandidates& candidates = scratch.candidates;
      candidates.start(static_cast<std::size_t>(m_units.outStart[unit + 1] - m_units.outStart[unit] + m_units.inStart[unit + 1] - m_units.inStart[unit]));

      // The arrays are read once, as the compiler has to do it for each link otherwise: for all it
      // knows, a write to a candidate changes them
      const int* const module = m_partition.modules().data();
      const int *const outTarget = m_units.outTarget.data(), *const inTarget = m_units.inTarget.data();
      const double *const outFlow = m_units.outFlow.data(), *const inFlow = m_units.inFlow.data();
      for (const auto link : rowPositions(m_units.outStart, unit))
        candidates.linked(module[outTarget[link]]).exit += outFlow[link];
      for (const auto link : rowPositions(m_units.inStart, unit))
        candidates.linked(module[inTarget[link]]).enter += inFlow[link];
      candidates.finishLinked();
      const ModuleFlow* const moduleFlow = m_partition.flows().data();
      for (const MoveCandidate& candidate : candidates.list())
        INFOMAP_PREFETCH(&moduleFlow[candidate.module]);

      if (m_options.usesEmptyModules && m_partition.hasEmptyModule() && m_partition.numUnitsIn(module[unit]) > 1)
        candidates.add(m_partition.emptyModule());

      if (m_asksCorrections) {
        for (const auto* correction : m_corrections) {
          scratch.proposed.clear();
          correction->proposeMoveTargets(unit, scratch.proposed);
          for (const int proposed : scratch.proposed)
            candidates.add(proposed);
        }
      }

      if (hasPartners(unit))
        addPartners(place, candidates);
    }

    // A unit without links, as a connected component is after aggregation, has no module to go to.
    // But it can pay to put it with others if the number of modules has a cost. So it is offered the
    // modules of the units that come next in the order, and as it stays in the sweeps they are new
    // ones each time.
    bool hasPartners(int unit) const
    {
      return HasPartners && m_options.usesEmptyModules && m_units.outStart[unit] == m_units.outStart[unit + 1] && m_units.inStart[unit] == m_units.inStart[unit + 1];
    }

    void addPartners(int place, MoveCandidates& candidates) const
    {
      constexpr int numPartners = 5;
      for (int i = 1; i <= numPartners; ++i)
        candidates.add(m_partition.moduleOf(m_order[(place + i) % m_units.n]));
    }

    double linkFlowTo(int module, const Scratch& scratch) const
    {
      const int place = scratch.candidates.find(module);
      if (place < 0)
        return 0.0;
      const MoveCandidate& candidate = scratch.candidates.list()[place];
      return candidate.enter + candidate.exit;
    }

    // The candidate that makes the codelength shortest. If several do, the one that the unit has the
    // most flow to over its links.
    Proposal bestMove(int unit, Scratch& scratch) const
    {
      const int own = m_partition.moduleOf(unit);
      const std::size_t numCandidates = scratch.candidates.size();
      const std::size_t numCorrections = m_corrections.size();
      const MoveCandidate* const candidates = scratch.candidates.list().data();
      const ModuleFlow* const moduleFlow = m_partition.flows().data();
      const IndexFlow index = m_partition.index();
      const FlowRates rates { m_units.flow[unit], m_units.enter[unit], m_units.exit[unit] };
      const double linkFlowToOwn = linkFlowTo(own, scratch);
      const LeavingUnit leaving(rates, moduleFlow[own], m_partition.flowToOwn<Teleport>(m_units, unit, linkFlowToOwn));
      const double moduleChange = leaving.moduleChange();
      const double* const correctionDeltas = priceCorrections(unit, scratch);

      const auto flowTo = [&](const MoveCandidate& candidate) {
        const double linkFlow = candidate.enter + candidate.exit;
        return m_partition.flowTo<Teleport>(m_units, unit, candidate.module, linkFlow);
      };
      const auto price = [&](std::size_t i) {
        double delta = changeIfMoved(index, leaving, moduleFlow[candidates[i].module], flowTo(candidates[i]));
        for (std::size_t c = 0; c < numCorrections; ++c)
          delta += correctionDeltas[c * numCandidates + i];
        return delta;
      };
      const auto lowerBound = [&](std::size_t i) {
        double bound = lowerBoundIfMoved(index, leaving, moduleChange, moduleFlow[candidates[i].module], flowTo(candidates[i]));
        for (std::size_t c = 0; c < numCorrections; ++c) {
          const double delta = correctionDeltas[c * numCandidates + i];
          bound += delta - boundRounding * std::abs(delta);
        }
        return bound - boundRounding;
      };

      // Most candidates are far worse than the best, and a lower bound without logarithms is enough
      // to see that. The one with the lowest bound gets its price first, and then only those that
      // could still win or tie.
      if (scratch.deltas.size() < numCandidates)
        scratch.deltas.resize(numCandidates);
      double* const deltas = scratch.deltas.data();
      std::size_t likely = numCandidates;
      double lowest = std::numeric_limits<double>::infinity();
      for (std::size_t i = 0; i < numCandidates; ++i) {
        if (candidates[i].module == own)
          continue;
        const double bound = lowerBound(i);
        deltas[i] = bound;
        // Written so that the compiler makes no branch, which would often be predicted wrong
        const bool isLowest = bound < lowest;
        likely = isLowest ? i : likely;
        lowest = isLowest ? bound : lowest;
      }
      const double likelyDelta = likely != numCandidates ? price(likely) : 0.0;
      const double worst = std::min(0.0, likelyDelta) + minMoveImprovement;

      int best = own, strongest = own;
      double bestDelta = 0.0, strongestDelta = 0.0, strongestExit = 0.0;
      for (std::size_t i = 0; i < numCandidates; ++i) {
        const MoveCandidate& candidate = candidates[i];
        if (candidate.module == own)
          continue;
        const double delta = i == likely ? likelyDelta : (deltas[i] > worst ? deltas[i] : price(i));
        if (delta < bestDelta - minMoveImprovement) {
          bestDelta = delta;
          best = candidate.module;
        }
        if (candidate.exit > strongestExit) {
          strongestExit = candidate.exit;
          strongest = candidate.module;
          strongestDelta = delta;
        }
      }
      if (strongest != own && strongestDelta <= bestDelta + minMoveImprovement)
        best = strongest;
      return { best, linkFlowToOwn, linkFlowTo(best, scratch) };
    }

    const double* priceCorrections(int unit, Scratch& scratch) const
    {
      const std::size_t numCandidates = scratch.candidates.size();
      startVisit(scratch);
      if (scratch.correctionDeltas.size() < m_corrections.size() * numCandidates)
        scratch.correctionDeltas.resize(m_corrections.size() * numCandidates);
      double* const deltas = scratch.correctionDeltas.data();
      for (std::size_t c = 0; c < m_corrections.size(); ++c)
        m_corrections[c]->moveDeltas(unit, m_partition.moduleOf(unit), scratch.candidates, m_partition.modules(), scratch.visits[c], deltas + c * numCandidates);
      return deltas;
    }

    void startVisit(Scratch& scratch) const
    {
      if (!m_corrections.empty())
        scratch.visits.assign(m_corrections.size(), {});
    }

    Outcome stay(int unit)
    {
      // No neighbour can bring back a unit without links
      m_isDirty[unit] = hasPartners(unit) ? 1 : 0;
      return Outcome::stays;
    }

    ModulePartition::Move moveOf(int unit, const Proposal& proposal) const
    {
      // Empty modules are alike, but the partition has one to take first
      const int to = m_partition.numUnitsIn(proposal.module) == 0 ? m_partition.emptyModule() : proposal.module;
      return m_partition.moveOf(m_units, unit, to, m_partition.flowToOwn<Teleport>(m_units, unit, proposal.linkFlowToOwn), m_partition.flowTo<Teleport>(m_units, unit, to, proposal.linkFlowToNew));
    }

    Outcome move(const ModulePartition::Move& move, Scratch& scratch)
    {
      for (std::size_t c = 0; c < m_corrections.size(); ++c) {
        m_correctionSum += m_corrections[c]->moveDelta(move.unit, move.from, move.to, scratch.visits[c]);
        m_corrections[c]->applyMove(move.unit, move.from, move.to);
      }
      m_partition.apply<Teleport>(m_units, move);

      m_isDirty[move.unit] = 1;
      for (const int neighbour : rowOf(m_units.outTarget, m_units.outStart, move.unit))
        m_isDirty[neighbour] = 1;
      for (const int neighbour : rowOf(m_units.inTarget, m_units.inStart, move.unit))
        m_isDirty[neighbour] = 1;
      return Outcome::moved;
    }

    void prefetchVisit(int place) const
    {
      if (place >= m_units.n || !m_isDirty[m_order[place]])
        return;
      const int unit = m_order[place];
      prefetchRow(m_units.outTarget, m_units.outStart, unit);
      prefetchRow(m_units.outFlow, m_units.outStart, unit);
      prefetchRow(m_units.inTarget, m_units.inStart, unit);
      prefetchRow(m_units.inFlow, m_units.inStart, unit);
      for (const auto* correction : m_corrections)
        correction->prefetchMoveDeltas(unit);
    }

    // Several units side by side

    // How many units to look at before any of them moves, or 1 for the plain sweep. If this share of
    // the units move, a round of R units makes about R * moveRate * (links per unit) / 2n of them
    // outdated. It does not depend on the number of threads, so neither does the result.
    int roundSizeFor(double moveRate) const
    {
      if (!m_problem.run().pricesAhead)
        return 1;
      const double linksPerUnit = static_cast<double>(m_units.outTarget.size() + m_units.inTarget.size()) / std::max(1, m_units.n);
      const double size = maxShareAgain * 2.0 * m_units.n / std::max(1e-9, linksPerUnit * moveRate);
      return size < minRoundSize ? 1 : static_cast<int>(std::min<double>(m_units.n, size));
    }

    // Take the next units to look at from this place in the order. Returns the place after them.
    int startRound(int place)
    {
      m_round.clear();
      for (; place < m_units.n && static_cast<int>(m_round.size()) < m_roundSize; ++place)
        if (m_isDirty[m_order[place]])
          m_round.push_back(place);
      for (const int inRound : m_round) {
        m_isDirty[m_order[inRound]] = 0; // Set again if a neighbour moves
        prepareCorrections(m_order[inRound]);
      }
      return place;
    }

    void proposeRound()
    {
      const int size = static_cast<int>(m_round.size());
      m_proposals.resize(m_round.size());
      std::exception_ptr error; // An exception must not leave the parallel region
#ifdef _OPENMP
#pragma omp parallel num_threads(m_numThreads) if (size >= minRoundSize)
#endif
      {
        int thread = 0;
#ifdef _OPENMP
        thread = omp_get_thread_num();
        if (thread == 0 && m_problem.run().recordTeamSize)
          m_problem.run().recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
        Scratch& scratch = m_scratch[thread];
#ifdef _OPENMP
#pragma omp for schedule(dynamic, 16)
#endif
        for (int i = 0; i < size; ++i) {
          try {
            faultinjection::inject(faultinjection::Site::InnerParallelMoveLoop);
            scratch.candidates.fit(m_units.n);
            m_proposals[i] = propose(m_round[i], scratch);
          } catch (...) {
#ifdef _OPENMP
#pragma omp critical(columnar_pricing_error)
#endif
            error = std::current_exception();
          }
        }
      }
      if (error)
        std::rethrow_exception(error);
    }

    // Make the moves of the round, in order. Returns how many units moved.
    int settleRound()
    {
      int numMoved = 0;
      for (std::size_t i = 0; i < m_round.size(); ++i) {
        Outcome outcome = settle(m_order[m_round[i]], m_proposals[i]);
        if (outcome == Outcome::outdated)
          outcome = visit(m_round[i]);
        numMoved += outcome == Outcome::moved ? 1 : 0;
      }
      return numMoved;
    }

    // Follow a proposal from before other units moved, if it still holds. The flow of the links does
    // if no neighbour has moved.
    Outcome settle(int unit, const Proposal& proposal)
    {
      if (m_isDirty[unit])
        return Outcome::outdated;
      if (proposal.module == m_partition.moduleOf(unit))
        return stay(unit);
      const ModulePartition::Move move = moveOf(unit, proposal);
      Scratch& scratch = m_scratch[0];
      startVisit(scratch);
      double delta = m_partition.changeOf(move);
      for (std::size_t c = 0; c < m_corrections.size(); ++c)
        delta += m_corrections[c]->moveDelta(unit, move.from, move.to, scratch.visits[c]);
      return delta < -minMoveImprovement ? this->move(move, scratch) : Outcome::outdated;
    }

    ModulePartition& m_partition;
    const ColumnarLevel& m_units;
    const IdVector<ColumnarCorrection*>& m_corrections;
    const ColumnarProblem& m_problem;
    const MoveLoopOptions& m_options;
    IdVector<Scratch>& m_scratch;
    const bool m_asksCorrections;
    int m_numThreads = 1;
    double m_correctionSum = 0.0;

    IdVector<int> m_order; // The units, in the order of the sweep
    IdVector<char> m_isDirty; // Whether to look at the unit

    int m_roundSize = 1;
    int m_numVisited = 0, m_numMoved = 0; // Since the round size was set
    IdVector<int> m_round; // Places in the order
    IdVector<Proposal> m_proposals; // For each unit of the round
  };

  template <TeleportKind Teleport, typename... Arguments>
  double runLoop(bool hasPartners, Arguments&&... arguments)
  {
    return hasPartners ? MoveLoopRun<Teleport, true>(arguments...).run() : MoveLoopRun<Teleport, false>(arguments...).run();
  }

} // namespace

double ColumnarMoveLoop::run(ModulePartition& partition, const ColumnarLevel& units, const IdVector<ColumnarCorrection*>& corrections, const ColumnarProblem& problem, const MoveLoopOptions& options)
{
  const bool hasPartners = std::any_of(corrections.begin(), corrections.end(), [](const auto* c) { return c->targetTopModules() > 0; });
  switch (partition.teleportKind()) {
  case TeleportKind::global:
    return runLoop<TeleportKind::global>(hasPartners, partition, units, corrections, problem, options, m_scratch);
  case TeleportKind::layered:
    return runLoop<TeleportKind::layered>(hasPartners, partition, units, corrections, problem, options, m_scratch);
  default:
    return runLoop<TeleportKind::none>(hasPartners, partition, units, corrections, problem, options, m_scratch);
  }
}

} // namespace infomap
