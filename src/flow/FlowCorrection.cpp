/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCorrection.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <utility>

namespace infomap {
namespace flow {

  namespace {

    constexpr unsigned int kNone = std::numeric_limits<unsigned int>::max();

    // Turn the number of links of each state, held at the next position, into where they start
    void sumStarts(std::vector<unsigned int>& start) { std::partial_sum(start.begin(), start.end(), start.begin()); }

    // The strongly connected groups of the states, as the group of each state. A group has a higher
    // number than those with links into it. Tarjan's algorithm along the links backwards, without
    // recursion.
    struct StrongGroups {
      explicit StrongGroups(const LinkSteps& steps, unsigned int numStates)
          : groupOf(numStates, kNone), m_visit(numStates, kNone), m_lowest(numStates)
      {
        std::vector<unsigned int> nextLink(steps.start.begin(), steps.start.end() - 1);
        std::vector<unsigned int> path;
        for (unsigned int root = 0; root < numStates; ++root) {
          if (m_visit[root] != kNone)
            continue;
          visit(root);
          path.push_back(root);
          while (!path.empty()) {
            const unsigned int state = path.back();
            if (nextLink[state] < steps.start[state + 1]) {
              const unsigned int source = steps.source[nextLink[state]++];
              if (m_visit[source] == kNone) {
                visit(source);
                path.push_back(source);
              } else if (groupOf[source] == kNone) {
                m_lowest[state] = std::min(m_lowest[state], m_visit[source]);
              }
              continue;
            }
            path.pop_back();
            if (!path.empty())
              m_lowest[path.back()] = std::min(m_lowest[path.back()], m_lowest[state]);
            if (m_lowest[state] == m_visit[state])
              closeGroup(state);
          }
        }
      }

      std::vector<unsigned int> groupOf;
      std::vector<unsigned int> states; // by group
      std::vector<unsigned int> start { 0 }; // of each group in the states, and one past the last

    private:
      void visit(unsigned int state)
      {
        m_visit[state] = m_lowest[state] = m_numVisited++;
        m_open.push_back(state);
      }

      void closeGroup(unsigned int first)
      {
        const auto group = static_cast<unsigned int>(start.size() - 1);
        unsigned int state = kNone;
        do {
          state = m_open.back();
          m_open.pop_back();
          groupOf[state] = group;
          states.push_back(state);
        } while (state != first);
        start.push_back(static_cast<unsigned int>(states.size()));
      }

      std::vector<unsigned int> m_visit; // Order of the first visit
      std::vector<unsigned int> m_lowest;
      std::vector<unsigned int> m_open; // Visited, but not yet in a group
      unsigned int m_numVisited = 0;
    };

    // The flow along each link, by source
    struct FlowByTarget {
      FlowByTarget(const LinkSteps& steps, const std::vector<double>& flow)
          : start(steps.numStates() + 2, 0), target(steps.source.size()), linkFlow(steps.source.size())
      {
        for (const unsigned int source : steps.source)
          ++start[source + 2];
        sumStarts(start);
        for (unsigned int state = 0; state < steps.numStates(); ++state) {
          for (unsigned int i = steps.start[state]; i < steps.start[state + 1]; ++i) {
            const unsigned int position = start[steps.source[i] + 1]++;
            target[position] = state;
            linkFlow[position] = steps.probability[i] * flow[steps.source[i]];
          }
        }
      }

      std::vector<unsigned int> start;
      std::vector<unsigned int> target;
      std::vector<double> linkFlow;
    };

    // Put each state in the group of the state that it has the most flow to and from, or in a new
    // group with it. There are at most half as many groups as states, since all have links to others.
    // States with little flow between them are not put together for want of others: the flow then
    // takes very many steps to find its balance between two such parts of a group.
    std::vector<unsigned int> joinByFlow(const LinkSteps& steps, const std::vector<double>& flow, unsigned int& numGroups)
    {
      const unsigned int numStates = steps.numStates();
      const FlowByTarget out(steps, flow);
      std::vector<unsigned int> groupOf(numStates, kNone);
      std::vector<double> flowBetween(numStates, 0.0);
      std::vector<unsigned int> neighbors;
      numGroups = 0;
      for (unsigned int state = 0; state < numStates; ++state) {
        if (groupOf[state] != kNone)
          continue;
        neighbors.clear();
        const auto add = [&](unsigned int neighbor, double linkFlow) {
          if (flowBetween[neighbor] == 0.0)
            neighbors.push_back(neighbor);
          flowBetween[neighbor] += linkFlow;
        };
        for (unsigned int i = steps.start[state]; i < steps.start[state + 1]; ++i)
          add(steps.source[i], steps.probability[i] * flow[steps.source[i]]);
        for (unsigned int i = out.start[state]; i < out.start[state + 1]; ++i)
          add(out.target[i], out.linkFlow[i]);

        unsigned int nearest = kNone;
        for (const unsigned int neighbor : neighbors) {
          if (nearest == kNone || flowBetween[neighbor] > flowBetween[nearest])
            nearest = neighbor;
        }
        for (const unsigned int neighbor : neighbors)
          flowBetween[neighbor] = 0.0;

        if (nearest != kNone && groupOf[nearest] != kNone) {
          groupOf[state] = groupOf[nearest];
          continue;
        }
        groupOf[state] = numGroups;
        if (nearest != kNone)
          groupOf[nearest] = numGroups;
        ++numGroups;
      }
      return groupOf;
    }

    // Take each group of states as one state. The flow becomes that of the groups.
    LinkSteps stepsOfGroups(const LinkSteps& steps, const std::vector<unsigned int>& groupOf, unsigned int numGroups, std::vector<double>& flow)
    {
      const unsigned int numStates = steps.numStates();
      std::vector<double> groupFlow(numGroups, 0.0);
      std::vector<unsigned int> start(numGroups + 2, 0);
      LinkSteps result;
      result.outside.assign(numGroups, 0.0);
      for (unsigned int state = 0; state < numStates; ++state) {
        groupFlow[groupOf[state]] += flow[state];
        result.outside[groupOf[state]] += flow[state] * steps.outside[state];
        ++start[groupOf[state] + 2];
      }
      sumStarts(start);
      std::vector<unsigned int> states(numStates);
      for (unsigned int state = 0; state < numStates; ++state)
        states[start[groupOf[state] + 1]++] = state;

      std::vector<unsigned int> position(numGroups, kNone); // of the link from each group, into this one
      result.start.push_back(0);
      for (unsigned int group = 0; group < numGroups; ++group) {
        for (unsigned int k = start[group]; k < start[group + 1]; ++k) {
          const unsigned int state = states[k];
          for (unsigned int i = steps.start[state]; i < steps.start[state + 1]; ++i) {
            const unsigned int source = groupOf[steps.source[i]];
            const double linkFlow = steps.probability[i] * flow[steps.source[i]];
            if (source == group)
              continue;
            if (position[source] == kNone || position[source] < result.start.back()) {
              position[source] = static_cast<unsigned int>(result.source.size());
              result.source.push_back(source);
              result.probability.push_back(0.0);
            }
            result.probability[position[source]] += linkFlow;
          }
        }
        result.start.push_back(static_cast<unsigned int>(result.source.size()));
      }
      for (std::size_t i = 0; i < result.source.size(); ++i)
        result.probability[i] /= groupFlow[result.source[i]];
      for (unsigned int group = 0; group < numGroups; ++group)
        result.outside[group] /= groupFlow[group];
      result.setLeaving();
      flow = std::move(groupFlow);
      return result;
    }

    double dot(const std::vector<double>& a, const std::vector<double>& b) { return std::inner_product(a.begin(), a.end(), b.begin(), 0.0); }

    // How the flow must arrive from outside for the states to have the given flow
    std::vector<double> arrivingFor(const LinkSteps& steps, const std::vector<double>& flow)
    {
      std::vector<double> arriving(flow.size());
      for (unsigned int state = 0; state < steps.numStates(); ++state)
        arriving[state] = steps.leaving[state] * flow[state] - steps.into(state, flow);
      return arriving;
    }

    // What arrives that the flow does not account for
    std::vector<double> restOf(const std::vector<double>& arriving, const LinkSteps& steps, const std::vector<double>& flow)
    {
      std::vector<double> rest = arrivingFor(steps, flow);
      std::transform(arriving.begin(), arriving.end(), rest.begin(), rest.begin(), std::minus<double>());
      return rest;
    }

    double sumOfSizes(const std::vector<double>& values)
    {
      return std::accumulate(values.begin(), values.end(), 0.0, [](double sum, double value) { return sum + std::abs(value); });
    }

    void passOver(const LinkSteps& steps, const std::vector<double>& arriving, std::vector<double>& flow, unsigned int state) noexcept
    {
      flow[state] = (arriving[state] + steps.into(state, flow)) / steps.leaving[state];
    }

  } // namespace

  void LinkSteps::setLeaving()
  {
    leaving = outside;
    for (std::size_t i = 0; i < source.size(); ++i)
      leaving[source[i]] += probability[i];
  }

  // A state is taken away at a time, and the walk steps past it instead. The probability to leave a
  // state is summed anew each time, as in LinkSteps, so nothing is subtracted.
  DenseSteps::DenseSteps(const LinkSteps& steps)
      : m_numStates(steps.numStates()), m_values(m_numStates * m_numStates, 0.0)
  {
    const auto value = [&](std::size_t target, std::size_t source) -> double& { return m_values[target * m_numStates + source]; };
    for (unsigned int state = 0; state < m_numStates; ++state) {
      for (unsigned int i = steps.start[state]; i < steps.start[state + 1]; ++i)
        value(state, steps.source[i]) += steps.probability[i];
    }
    std::vector<double> outside = steps.outside;
    for (std::size_t k = 0; k < m_numStates; ++k) {
      double leaving = outside[k];
      for (std::size_t target = k + 1; target < m_numStates; ++target)
        leaving += value(target, k);
      value(k, k) = leaving;
      for (std::size_t target = k + 1; target < m_numStates; ++target) {
        value(target, k) /= leaving;
        for (std::size_t source = k + 1; source < m_numStates; ++source)
          value(target, source) += value(target, k) * value(k, source);
      }
      for (std::size_t source = k + 1; source < m_numStates; ++source)
        outside[source] += outside[k] / leaving * value(k, source);
    }
  }

  void DenseSteps::solve(double* flow) const noexcept
  {
    for (std::size_t row = 1; row < m_numStates; ++row) {
      const double* const values = &m_values[row * m_numStates];
      for (std::size_t column = 0; column < row; ++column)
        flow[row] += values[column] * flow[column];
    }
    for (std::size_t row = m_numStates; row-- > 0;) {
      const double* const values = &m_values[row * m_numStates];
      for (std::size_t column = row + 1; column < m_numStates; ++column)
        flow[row] += values[column] * flow[column];
      flow[row] /= values[row];
    }
  }

  void ConnectedFlow::group(std::vector<double> flow)
  {
    // Every state has a part of its group, also one that has no flow yet
    for (double& stateFlow : flow)
      stateFlow = std::max(stateFlow, 1e-100);

    m_levels.resize(1);
    while (m_levels.back().steps.numStates() > DenseSteps::kMaxStates) {
      Level& level = m_levels.back();
      const std::vector<double> stateFlow = flow;
      unsigned int numGroups = 0;
      level.groupOf = joinByFlow(level.steps, flow, numGroups);
      Level next;
      next.steps = stepsOfGroups(level.steps, level.groupOf, numGroups, flow);
      // Join the groups once more, as the levels have too many links in all with the first ones
      if (numGroups > DenseSteps::kMaxStates) {
        const auto groupOfGroup = joinByFlow(next.steps, flow, numGroups);
        next.steps = stepsOfGroups(next.steps, groupOfGroup, numGroups, flow);
        for (unsigned int& group : level.groupOf)
          group = groupOfGroup[group];
      }
      level.partOfGroup.resize(stateFlow.size());
      for (std::size_t state = 0; state < stateFlow.size(); ++state)
        level.partOfGroup[state] = stateFlow[state] / flow[level.groupOf[state]];
      m_levels.push_back(std::move(next));
    }

    m_top = DenseSteps(m_levels.back().steps);
  }

  std::vector<double> ConnectedFlow::solve(const std::vector<double>& arriving) const
  {
    // One round is enough in most networks. More are for link weights so uneven that the parts of
    // the groups are far off at first, where a round can add more error than it takes away.
    constexpr int kMaxRounds = 20;
    constexpr double kMaxRest = 0.6;
    std::vector<double> flow = solve(0, arriving);
    for (int round = 1; round < kMaxRounds; ++round) {
      const std::vector<double> rest = restOf(arriving, m_levels[0].steps, flow);
      if (sumOfSizes(rest) <= kMaxRest * sumOfSizes(arriving))
        break;
      const std::vector<double> added = solve(0, rest);
      std::transform(flow.begin(), flow.end(), added.begin(), flow.begin(), std::plus<double>());
    }
    return flow;
  }

  std::vector<double> ConnectedFlow::solve(std::size_t level, const std::vector<double>& arriving) const
  {
    constexpr int kNumPasses = 2;
    if (level + 1 == m_levels.size()) {
      std::vector<double> flow = arriving;
      m_top.solve(flow.data());
      return flow;
    }

    const LinkSteps& steps = m_levels[level].steps;
    const auto& groupOf = m_levels[level].groupOf;
    const auto& partOfGroup = m_levels[level].partOfGroup;
    const unsigned int numStates = steps.numStates();
    std::vector<double> flow(numStates, 0.0);
    for (int pass = 0; pass < kNumPasses; ++pass) {
      for (unsigned int state = 0; state < numStates; ++state)
        passOver(steps, arriving, flow, state);
    }

    const std::vector<double> rest = restOf(arriving, steps, flow);
    std::vector<double> arrivingAtGroup(m_levels[level + 1].steps.numStates(), 0.0);
    for (unsigned int state = 0; state < numStates; ++state)
      arrivingAtGroup[groupOf[state]] += rest[state];
    const std::vector<double> groupFlow = solveTwice(level + 1, arrivingAtGroup);
    for (unsigned int state = 0; state < numStates; ++state)
      flow[state] += partOfGroup[state] * groupFlow[groupOf[state]];

    for (int pass = 0; pass < kNumPasses; ++pass) {
      for (unsigned int state = numStates; state-- > 0;)
        passOver(steps, arriving, flow, state);
    }
    return flow;
  }

  // Solve again for what the first solution leaves, and weight the two to leave as little as
  // possible (least squares). With one solution per level, the errors of the levels add up.
  std::vector<double> ConnectedFlow::solveTwice(std::size_t level, const std::vector<double>& arriving) const
  {
    std::vector<double> flow = solve(level, arriving);
    if (level + 1 == m_levels.size())
      return flow;

    const auto ratio = [](double a, double b) { return b > 0.0 ? a / b : 0.0; };
    const LinkSteps& steps = m_levels[level].steps;
    const std::size_t numStates = flow.size();
    const std::vector<double> first = arrivingFor(steps, flow);
    const double weight = ratio(dot(first, arriving), dot(first, first));
    std::vector<double> rest(numStates);
    for (std::size_t i = 0; i < numStates; ++i)
      rest[i] = arriving[i] - weight * first[i];

    const std::vector<double> secondFlow = solve(level, rest);
    std::vector<double> second = arrivingFor(steps, secondFlow);
    const double overlap = ratio(dot(second, first), dot(first, first));
    for (std::size_t i = 0; i < numStates; ++i)
      second[i] -= overlap * first[i];
    const double secondWeight = ratio(dot(second, rest), dot(second, second));
    for (std::size_t i = 0; i < numStates; ++i)
      flow[i] = (weight - secondWeight * overlap) * flow[i] + secondWeight * secondFlow[i];
    return flow;
  }

  FlowCorrection::FlowCorrection(const std::vector<FlowLink>& links, const std::vector<double>& linkRate)
  {
    const auto numStates = static_cast<unsigned int>(linkRate.size());
    LinkSteps all;
    all.start.assign(numStates + 2, 0);
    for (const auto& link : links)
      ++all.start[link.target + 2];
    sumStarts(all.start);
    all.source.resize(links.size());
    all.probability.resize(links.size());
    for (const auto& link : links) {
      const unsigned int position = all.start[link.target + 1]++;
      all.source[position] = link.source;
      all.probability[position] = linkRate[link.source] * link.flow;
    }
    all.start.pop_back();

    StrongGroups strong(all, numStates);
    std::vector<unsigned int> indexInGroup(numStates);
    m_between.start.reserve(numStates + 1);
    m_between.start.push_back(0);
    m_between.outside.reserve(numStates);
    for (unsigned int state = 0; state < numStates; ++state) {
      for (unsigned int i = all.start[state]; i < all.start[state + 1]; ++i) {
        const unsigned int source = all.source[i];
        if (strong.groupOf[source] != strong.groupOf[state]) {
          m_between.source.push_back(source);
          m_between.probability.push_back(all.probability[i]);
        }
      }
      // Not zero, for a rate that is lost in rounding
      m_between.outside.push_back(std::max(1.0 - linkRate[state], std::numeric_limits<double>::epsilon()));
      m_between.start.push_back(static_cast<unsigned int>(m_between.source.size()));
    }

    m_between.setLeaving();

    const auto numGroups = static_cast<unsigned int>(strong.start.size() - 1);
    m_groups.reserve(numGroups);
    for (unsigned int group = 0; group < numGroups; ++group) {
      const unsigned int first = strong.start[group];
      const unsigned int size = strong.start[group + 1] - first;
      const unsigned int* const states = &strong.states[first];
      for (unsigned int k = 0; k < size; ++k)
        indexInGroup[states[k]] = k;
      const bool isDense = size <= DenseSteps::kMaxStates;
      m_groups.push_back({ first, size, isDense ? Solver::Dense : Solver::Connected, static_cast<unsigned int>(isDense ? m_dense.size() : m_connected.size()) });
      if (size == 1)
        continue;

      LinkSteps steps;
      steps.start.push_back(0);
      for (unsigned int k = 0; k < size; ++k) {
        const unsigned int state = states[k];
        for (unsigned int i = all.start[state]; i < all.start[state + 1]; ++i) {
          const unsigned int source = all.source[i];
          if (source != state && strong.groupOf[source] == group) {
            steps.source.push_back(indexInGroup[source]);
            steps.probability.push_back(all.probability[i]);
          }
        }
        steps.start.push_back(static_cast<unsigned int>(steps.source.size()));
        steps.outside.push_back(m_between.leaving[state]);
      }
      steps.setLeaving();
      if (isDense)
        m_dense.emplace_back(steps);
      else
        m_connected.emplace_back(std::move(steps));
    }
    m_states = std::move(strong.states);
  }

  void FlowCorrection::groupByFlow(const std::vector<double>& flow)
  {
    for (const auto& group : m_groups) {
      if (group.solver != Solver::Connected)
        continue;
      std::vector<double> groupFlow(group.numStates);
      for (unsigned int k = 0; k < group.numStates; ++k)
        groupFlow[k] = flow[m_states[group.firstState + k]];
      m_connected[group.index].group(std::move(groupFlow));
    }
  }

  void FlowCorrection::correct(const std::vector<double>& before, std::vector<double>& after)
  {
    // The first flows are far from the stationary one, and tell less well which states belong together
    constexpr unsigned int kNumCorrectionsPerGrouping = 10;
    if (m_numCorrections++ % kNumCorrectionsPerGrouping == 0)
      groupByFlow(before);

    std::vector<double> spread(after.size(), 0.0);
    std::vector<double> groupFlow;
    double sum = 0.0;
    double newSum = 0.0;
    for (const auto& group : m_groups) {
      const unsigned int* const states = &m_states[group.firstState];
      groupFlow.resize(group.numStates);
      for (unsigned int k = 0; k < group.numStates; ++k)
        groupFlow[k] = after[states[k]] - before[states[k]] + m_between.into(states[k], spread);
      if (group.numStates == 1)
        groupFlow[0] /= m_between.leaving[states[0]];
      else if (group.solver == Solver::Dense)
        m_dense[group.index].solve(groupFlow.data());
      else
        groupFlow = m_connected[group.index].solve(groupFlow);
      for (unsigned int k = 0; k < group.numStates; ++k) {
        spread[states[k]] = groupFlow[k];
        sum += after[states[k]];
        after[states[k]] = std::max(0.0, before[states[k]] + groupFlow[k]);
        newSum += after[states[k]];
      }
    }
    if (newSum > 0.0) {
      for (double& flow : after)
        flow *= sum / newSum;
    }
  }

} // namespace flow
} // namespace infomap
