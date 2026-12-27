/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_CALCULATOR_ITERATION_H_
#define FLOW_CALCULATOR_ITERATION_H_

#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <vector>

namespace infomap {

struct Config;

namespace detail {

  // Divide by the sum, unless it is zero or not finite: such a total has no meaningful
  // normalization. Leaving the vector untouched keeps the degenerate state recognizable (an
  // all-zero distribution) instead of turning every entry into NaN, and
  // InfomapBase::RunSession::checkFlowPostCondition -- run after initNetwork on the run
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

  // The outcome of a power iteration
  struct FlowIteration {
    unsigned int iterations = 0;
    double error = 0.0;
    // The error is within tolerance or at the rounding floor, which can be so also when the
    // last allowed iteration is the one that gets there
    bool converged = true;
    // The plain iteration's change shrank by this factor per step: an estimate of the
    // walk's second-largest eigenvalue, so how slowly it mixes. NaN if never measured.
    double rate = std::numeric_limits<double>::quiet_NaN();
    // How many steps had their result mixed with earlier ones.
    unsigned int acceleratedIterations = 0;
  };

  // One step of a power iteration, given the number of steps taken: reads the flow, writes
  // the next flow into it and returns the L1 change.
  using FlowStep = std::function<double(unsigned int iteration)>;

  // Iterate a flow step to its stationary flow. The iteration stops when the change
  // is within --flow-tolerance, or when rounding stops it from falling further:
  // that floor lies between 1e-15 and 1e-13 on the benchmark networks, above the
  // default tolerance on some of them. Only --max-flow-iterations, when set,
  // caps the count. The last step is never mixed, so `flow` is what the step itself
  // wrote.
  FlowIteration iterateToStationaryFlow(const Config& config, std::vector<double>& flow, const FlowStep& step);

  // As FlowStep, for a walk that teleports with probability alpha and follows links with beta
  using TeleportingFlowStep = std::function<double(unsigned int iteration, double alpha, double beta)>;

  // Iterate a step that teleports with the given probability to its stationary flow
  FlowIteration iterateTeleportingFlow(const Config& config, std::vector<double>& flow, double teleportationProbability, const TeleportingFlowStep& step);

} // namespace detail
} // namespace infomap

#endif // FLOW_CALCULATOR_ITERATION_H_
