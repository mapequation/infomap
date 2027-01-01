/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_CORRECTION_H_
#define FLOW_CORRECTION_H_

#include "FlowLinks.h"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace infomap {
namespace flow {

  // The probabilities to step from one state to another, by target. The steps from a state to
  // itself are left out, which only matters for how often the walk leaves the state.
  struct LinkSteps {
    // The sum over the links into a state of the step probability times the value at the source
    double into(unsigned int state, const std::vector<double>& values) const noexcept
    {
      double sum = 0.0;
      for (unsigned int i = start[state]; i < start[state + 1]; ++i)
        sum += probability[i] * values[source[i]];
      return sum;
    }

    // Call when the rest is set. A sum has no rounding error to speak of also where the walk
    // almost never leaves, as one minus the probability to stay would have.
    void setLeaving();

    unsigned int numStates() const noexcept { return static_cast<unsigned int>(outside.size()); }

    std::vector<unsigned int> start; // of the links into each state, and one past the last
    std::vector<unsigned int> source;
    std::vector<double> probability;
    std::vector<double> outside; // The probability to teleport, or to step to a state that is not here
    std::vector<double> leaving; // each state, to another one or outside
  };

  // A few states whose equations are solved exactly, by Gaussian elimination
  class DenseSteps {
  public:
    static constexpr unsigned int kMaxStates = 16;

    DenseSteps() = default;
    explicit DenseSteps(const LinkSteps& steps);

    // Replace the flow that arrives at each state from outside by the flow of the state
    void solve(double* flow) const noexcept;

  private:
    std::size_t m_numStates = 0;
    std::vector<double> m_values; // The two triangles, by target
  };

  /**
   * The flow of a strongly connected group of states, given the flow that arrives there from outside.
   *
   * A walk that seldom teleports stays long among states that link mostly to each other, and a step
   * hardly changes how the flow is shared between two such groups. The states are therefore grouped
   * by where the flow goes, the groups are grouped in the same way, and so on. The flow of the
   * groups is found first, from the links between them, and a few passes over the states then even
   * out what is left within the groups.
   */
  class ConnectedFlow {
  public:
    explicit ConnectedFlow(LinkSteps steps) : m_levels(1) { m_levels[0].steps = std::move(steps); }

    // Group the states anew. A state's part of the flow of its group is what it has of the given flow.
    void group(std::vector<double> flow);

    // The flow of each state, to within a part of what arrives
    std::vector<double> solve(const std::vector<double>& arriving) const;

  private:
    struct Level {
      LinkSteps steps;
      std::vector<unsigned int> groupOf; // each state, which is a state of the next level
      std::vector<double> partOfGroup;
    };

    std::vector<double> solve(std::size_t level, const std::vector<double>& arriving) const;
    std::vector<double> solveTwice(std::size_t level, const std::vector<double>& arriving) const;

    std::vector<Level> m_levels;
    DenseSteps m_top;
  };

  /**
   * Corrects the flow of a walk that follows links and seldom teleports, between the steps of the
   * iteration to its stationary flow.
   *
   * The change of the flow in a step is flow that the walk has only begun to spread. The correction
   * is all the flow that comes of the change as it follows the links until it teleports. What
   * lands from the teleportation is left for the next step. The states are taken by strongly
   * connected group, each group after those with links into it, so no flow comes back to a group
   * that is done. Most groups have a single state or a few in networks of observed paths, and are
   * solved exactly.
   */
  class FlowCorrection {
  public:
    // The walk follows a link from a state at the given rate, and otherwise teleports. The value of
    // a link is the probability that the walk takes it when it follows one.
    FlowCorrection(const std::vector<FlowLink>& links, const std::vector<double>& linkRate);

    // Given the flow before a step, and after it
    void correct(const std::vector<double>& before, std::vector<double>& after);

  private:
    enum class Solver : std::uint8_t { Dense,
                                       Connected };

    struct Group {
      unsigned int firstState; // in m_states
      unsigned int numStates;
      Solver solver;
      unsigned int index; // among the groups with that solver
    };

    void groupByFlow(const std::vector<double>& flow);

    std::vector<unsigned int> m_states; // by group
    std::vector<Group> m_groups; // each after those with links into it
    LinkSteps m_between; // the groups, and what leaves the states that are alone
    std::vector<DenseSteps> m_dense;
    std::vector<ConnectedFlow> m_connected;
    unsigned int m_numCorrections = 0;
  };

} // namespace flow
} // namespace infomap

#endif // FLOW_CORRECTION_H_
