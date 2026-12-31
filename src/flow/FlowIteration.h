/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_ITERATION_H_
#define FLOW_ITERATION_H_

#include "../network/StateNetwork.h"

#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <vector>

namespace infomap {

struct Config;

namespace flow {

  // Divide by the sum, unless it is zero or not finite: such a total has no meaningful
  // normalization. Leaving the vector untouched keeps the degenerate state recognizable (an
  // all-zero distribution) instead of turning every entry into NaN, and
  // checkFlow() in the run -- run after initNetwork on the run
  // path -- reports it with context.
  inline void normalize(std::vector<double>& v, const double sum) noexcept
  {
    if (sum == 0.0 || !std::isfinite(sum))
      return;
    for (auto& numerator : v) {
      numerator /= sum;
    }
  }

  inline void normalize(std::vector<double>& v) noexcept
  {
    normalize(v, std::accumulate(v.cbegin(), v.cend(), 0.0));
  }

  // What to divide the flow by after a last step without teleportation: the flow on the nodes that
  // have out-links. If there is none, no link gets any flow and there is nothing to divide.
  inline double flowOfLastStep(double danglingRank) noexcept
  {
    const double sum = 1.0 - danglingRank;
    return sum > 0.0 ? sum : 1.0;
  }

  using FlowConvergence = StateNetwork::FlowConvergence;

  // One step of a power iteration, given the number of steps taken: reads the flow, writes
  // the next flow into it and returns the L1 change.
  using FlowStep = std::function<double(unsigned int iteration)>;

  // Iterate a flow step to its stationary flow. The iteration stops when the change
  // is within --flow-tolerance, or when rounding stops it from falling further:
  // that floor lies between 1e-15 and 1e-13 on the benchmark networks, above the
  // default tolerance on some of them. Only --max-flow-iterations, when set,
  // caps the count. The last step is never mixed, so `flow` is what the step itself
  // wrote.
  FlowConvergence iterateToStationaryFlow(const Config& config, std::vector<double>& flow, const FlowStep& step);

  // Changes the flow that a step wrote, given the flow that the step read, to be nearer the
  // stationary flow
  using FlowStepCorrection = std::function<void(const std::vector<double>& before, std::vector<double>& flow)>;

  // The same with each step corrected, after some plain ones, for a walk that takes very many plain
  // steps to its stationary flow. If the corrections stop helping, the plain iteration goes on from
  // the best flow. `flow` is what a step itself wrote here too. --min-flow-iterations is for the
  // plain iteration: a corrected step does what can take hundreds of plain ones.
  FlowConvergence iterateToStationaryFlow(const Config& config, std::vector<double>& flow, const FlowStep& step, const FlowStepCorrection& correct);

  // As FlowStep, for a walk that teleports with probability alpha and follows links with beta
  using TeleportingFlowStep = std::function<double(unsigned int iteration, double alpha, double beta)>;

  // Iterate a step that teleports with the given probability to its stationary flow
  FlowConvergence iterateTeleportingFlow(const Config& config, std::vector<double>& flow, double teleportationProbability, const TeleportingFlowStep& step);

} // namespace flow
} // namespace infomap

#endif // FLOW_ITERATION_H_
