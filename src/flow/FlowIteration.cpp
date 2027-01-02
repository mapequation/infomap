/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowIteration.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../config/Config.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <limits>

namespace infomap {
namespace flow {

  namespace {

    // Anderson acceleration (type II) of the power iteration toward the stationary flow.
    // A power iteration shrinks its error by the step's second-largest eigenvalue each
    // time. Under --regularized on a state network that can be 0.998 or more, as the prior
    // on a higher-order network seldom teleports and the walk almost only follows its links,
    // and the plain iteration can take more than 20,000 steps to converge. This replaces each
    // step's result by the combination of the last few results whose changes cancel best,
    // which removes the slowest modes, and a few hundred steps are enough. Each step costs a
    // few vector passes on top of the walk.
    class FlowAcceleration {
    public:
      // `x` is the flow a step read and `g` the flow it wrote; `g` becomes the mix.
      void mix(const std::vector<double>& x, std::vector<double>& g)
      {
        if (!m_haveLast) {
          start(x, g);
          return;
        }
        const StepSums sums = storeChanges(x, g);
        std::array<double, kMemory> weights {};
        if (!findWeights(sums.changesTimesF, weights) || !combine(g, weights, sums.totalFlow))
          reset();
      }

      void reset() noexcept
      {
        m_cols = 0;
        m_next = 0;
        m_haveLast = false;
      }

    private:
      static constexpr unsigned int kMemory = 8;

      struct StepSums {
        std::array<double, kMemory> changesTimesF {}; // Each stored change of f times f
        double totalFlow = 0.0;
      };

      // The first step only records f = g - x and g: a change needs two of each. The stored
      // changes start as zeros, which add nothing to the sums of the steps that follow.
      void start(const std::vector<double>& x, const std::vector<double>& g)
      {
        const std::size_t n = g.size();
        m_fPrev.resize(n);
        std::transform(g.begin(), g.end(), x.begin(), m_fPrev.begin(), std::minus<double>());
        m_gPrev = g;
        m_dF.assign(n * kMemory, 0.0);
        m_dG.assign(n * kMemory, 0.0);
        m_haveLast = true;
      }

      // One pass over the flow for everything the least squares needs: this step's changes of f
      // and g, the new change of f times every stored one (the new row of the Gram matrix), and
      // every stored change of f times f (the right-hand side). The loops run over all kMemory
      // stored changes, used or not, and through plain pointers: with a fixed count the compiler
      // keeps the running sums in registers and adds them side by side.
      StepSums storeChanges(const std::vector<double>& x, const std::vector<double>& g)
      {
        const unsigned int slot = m_next;
        m_next = (m_next + 1) % kMemory;
        // A copy of kMemory, as std::min takes a reference, for which C++14 needs a definition
        // of the member outside the class
        m_cols = std::min(m_cols + 1, static_cast<unsigned int>(kMemory));

        const double* const xs = x.data();
        const double* const gs = g.data();
        double* const fPrev = m_fPrev.data();
        double* const gPrev = m_gPrev.data();
        double* const dF = m_dF.data();
        double* const dG = m_dG.data();
        std::array<double, kMemory> gramRow {};
        std::array<double, kMemory> rhs {};
        double sumG = 0.0;
        const std::size_t n = g.size();
        for (std::size_t i = 0; i < n; ++i) {
          const double f = gs[i] - xs[i];
          const double df = f - fPrev[i];
          double* const stored = dF + i * kMemory;
          stored[slot] = df;
          dG[i * kMemory + slot] = gs[i] - gPrev[i];
          for (unsigned int k = 0; k < kMemory; ++k) {
            gramRow[k] += df * stored[k];
            rhs[k] += stored[k] * f;
          }
          sumG += gs[i];
          fPrev[i] = f;
          gPrev[i] = gs[i];
        }
        for (unsigned int k = 0; k < m_cols; ++k)
          m_gram[slot][k] = m_gram[k][slot] = gramRow[k];
        return { rhs, sumG };
      }

      // Least squares: the weights that minimize |f - dF weights|, from the Gram matrix with a
      // little ridge so near-parallel columns stay solvable. Returns false if there are none.
      bool findWeights(const std::array<double, kMemory>& rhs, std::array<double, kMemory>& weights) const noexcept
      {
        double trace = 0.0;
        for (unsigned int r = 0; r < m_cols; ++r)
          trace += m_gram[r][r];
        std::array<std::array<double, kMemory + 1>, kMemory> a {};
        for (unsigned int r = 0; r < m_cols; ++r) {
          for (unsigned int c = 0; c < m_cols; ++c)
            a[r][c] = m_gram[r][c];
          a[r][r] += 1e-10 * trace / m_cols;
          a[r][m_cols] = rhs[r];
        }
        return solve(a, weights);
      }

      // Mix the step's result with the stored ones, and keep it a flow: no negative entries, the
      // step's own total. The weights of unused stored changes are zero. If nothing is left the
      // result is put back, and false returned.
      bool combine(std::vector<double>& g, const std::array<double, kMemory>& weights, double totalFlow) const
      {
        const std::size_t n = g.size();
        double* const gs = g.data();
        const double* const dG = m_dG.data();
        double sum = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
          const double* const stored = dG + i * kMemory;
          double v = gs[i];
          for (unsigned int k = 0; k < kMemory; ++k)
            v -= weights[k] * stored[k];
          v = std::max(0.0, v);
          gs[i] = v;
          sum += v;
        }
        if (!(sum > 0.0)) {
          g = m_gPrev;
          return false;
        }
        const double scale = totalFlow / sum;
        for (double& flow : g)
          flow *= scale;
        return true;
      }

      // Gaussian elimination with partial pivoting on the m_cols x (m_cols + 1) system.
      bool solve(std::array<std::array<double, kMemory + 1>, kMemory>& a, std::array<double, kMemory>& x) const noexcept
      {
        const unsigned int m = m_cols;
        for (unsigned int c = 0; c < m; ++c) {
          const auto pivot = std::max_element(a.begin() + c, a.begin() + m, [c](const auto& row1, const auto& row2) {
            return std::abs(row1[c]) < std::abs(row2[c]);
          });
          if (!(std::abs((*pivot)[c]) > 0.0)) {
            return false;
          }
          std::swap(a[c], *pivot);
          for (unsigned int r = c + 1; r < m; ++r) {
            const double factor = a[r][c] / a[c][c];
            for (unsigned int k = c; k <= m; ++k) {
              a[r][k] -= factor * a[c][k];
            }
          }
        }
        for (unsigned int r = m; r-- > 0;) {
          double v = a[r][m];
          for (unsigned int k = r + 1; k < m; ++k) {
            v -= a[r][k] * x[k];
          }
          x[r] = v / a[r][r];
          if (!std::isfinite(x[r])) {
            return false;
          }
        }
        return true;
      }

      std::vector<double> m_fPrev, m_gPrev;
      // The last kMemory changes of f and of g, a node's kMemory values side by side:
      // each pass then reads one stream per array instead of kMemory. With one vector
      // per stored change, a mixed step cost five plain steps.
      std::vector<double> m_dF, m_dG;
      std::array<std::array<double, kMemory>, kMemory> m_gram {};
      unsigned int m_cols = 0;
      unsigned int m_next = 0;
      bool m_haveLast = false;
    };

    // How much each step changed the flow, which says when the flow is stationary
    class ChangePerStep {
    public:
      explicit ChangePerStep(double flowTolerance) : m_floor(std::max(flowTolerance, 1e3 * std::numeric_limits<double>::epsilon())) {}

      void add(double change)
      {
        m_changes.push_back(change);
        if (change < 0.5 * m_halvedTo) {
          m_halvedTo = change;
          m_halvedAt = numSteps();
        }
        if (change < 0.99 * m_fellTo) {
          m_fellTo = change;
          m_fellAt = numSteps();
        }
      }

      unsigned int numSteps() const noexcept { return static_cast<unsigned int>(m_changes.size()); }
      double last() const { return m_changes.back(); }
      // The change that many steps before the last one
      double before(std::size_t numStepsBefore) const { return m_changes[m_changes.size() - 1 - numStepsBefore]; }
      // The factor that the change shrank by per step, over the last ones
      double rate(std::size_t window) const { return std::pow(last() / before(window), 1.0 / static_cast<double>(window)); }

      bool isAboveFloor() const { return last() > m_floor; }
      // Far enough above the floor that rounding has not yet flattened the decay
      bool isFarAboveFloor() const { return last() > 1e3 * m_floor; }
      // At or below the rounding floor, a change that has not halved for a while has converged
      bool isAtFloor() const { return last() <= m_floor && numSteps() - m_halvedAt >= 50; }
      // Anywhere, one that has not fallen 1% for long is stuck
      bool isStuck() const noexcept { return numSteps() - m_fellAt >= 1000; }

    private:
      double m_floor;
      std::vector<double> m_changes;
      double m_halvedTo = std::numeric_limits<double>::infinity();
      double m_fellTo = std::numeric_limits<double>::infinity();
      unsigned int m_halvedAt = 0;
      unsigned int m_fellAt = 0;
    };

    /**
     * Decides which steps to mix with FlowAcceleration.
     *
     * Mixing starts on a slow iteration, as a fast one converges in a few hundred plain steps,
     * which is cheaper than mixing them. A mixed step costs about two plain steps, so mixing
     * pays only while one mixed step shrinks the change as much as two plain steps would. The
     * plain rate it is compared with dates from before the mixing, when the plain iteration was
     * at its fastest, so the comparison can stop mixing that would pay. After some plain steps
     * mixing starts again if they are still slow, however the last mixing went: how well it goes
     * varies much between its starts. The iteration goes on from the best of the mixed steps, and a
     * plain step never increases the change, so a mixing that fails costs its steps and no more.
     */
    class MixingRule {
    public:
      bool isMixing() const noexcept { return m_isMixing; }
      unsigned int numMixedSteps() const noexcept { return m_numMixedSteps; }
      // The rate of the plain iteration before any mixing. NaN if never measured.
      double firstPlainRate() const noexcept { return m_firstPlainRate; }

      // Call after each step. The rate is measured over steps that each read the result of the
      // step before: the change of a step that reads a mix, or the start, says nothing about it.
      void measurePlainRate(const ChangePerStep& change)
      {
        m_numPlainSteps = m_nextReadsMix ? 0 : m_numPlainSteps + 1;
        m_nextReadsMix = false;
        const std::size_t window = std::min(m_numPlainSteps, static_cast<unsigned int>(kRateWindow));
        if (window == 0 || !isMeasurable(change) || !(change.before(window) > 0.0))
          return;
        m_plainRate = change.rate(window);
        if (!m_isMixing && m_numMixedSteps == 0)
          m_firstPlainRate = m_plainRate;
      }

      // Call after a plain step
      void startIfSlow(const ChangePerStep& change)
      {
        if (m_numPlainSteps < m_numStepsToWait || !isMeasurable(change))
          return;
        m_isMixing = m_plainRate > kSlowRate;
        m_numStepsInRun = 0;
      }

      // Call after a step taken while mixing. Returns whether to mix its result.
      bool isStillWorthIt(const ChangePerStep& change)
      {
        ++m_numStepsInRun;
        if (m_numStepsInRun % kMixWindow == 0 && change.isAboveFloor()) {
          m_isMixing = !(worthOfMixedStep(change.rate(kMixWindow)) < kMixCost);
          if (m_isMixing)
            m_numStepsToWait = kStepsBetweenRuns;
          else if (m_numStepsInRun == kMixWindow)
            m_numStepsToWait = std::max(2 * m_numStepsToWait, static_cast<unsigned int>(kStepsBetweenRuns));
        }
        m_nextReadsMix = m_isMixing;
        if (m_isMixing)
          ++m_numMixedSteps;
        return m_isMixing;
      }

    private:
      static constexpr double kSlowRate = 0.95;
      static constexpr unsigned int kRateWindow = 10;
      static constexpr double kMixCost = 2.0;
      static constexpr unsigned int kStepsBetweenRuns = 30;
      static constexpr unsigned int kMixWindow = 50;

      // Close to the floor a fast iteration looks slow. One that has been mixed is slow.
      bool isMeasurable(const ChangePerStep& change) const { return m_numMixedSteps == 0 ? change.isFarAboveFloor() : change.isAboveFloor(); }

      // How many plain steps shrink the change as much as a mixed one
      double worthOfMixedStep(double mixedRate) const
      {
        if (!(mixedRate < 1.0))
          return 0.0;
        if (!(m_plainRate < 1.0) || !(mixedRate > 0.0))
          return std::numeric_limits<double>::infinity();
        return std::log(mixedRate) / std::log(m_plainRate);
      }

      bool m_isMixing = false;
      bool m_nextReadsMix = true;
      unsigned int m_numPlainSteps = 0; // In a row
      unsigned int m_numStepsToWait = kRateWindow; // Plain ones before the next run
      unsigned int m_numStepsInRun = 0; // Since the mixing started
      unsigned int m_numMixedSteps = 0;
      double m_plainRate = std::numeric_limits<double>::quiet_NaN();
      double m_firstPlainRate = std::numeric_limits<double>::quiet_NaN();
    };

    // What the step of a run of mixed steps that changed the flow the least wrote. The change of a
    // mixed step can grow, so the last step of a run can be far worse.
    class BestStep {
    public:
      void add(double change, const std::vector<double>& flow)
      {
        if (!(change < m_change))
          return;
        m_change = change;
        m_flow = flow;
      }

      // Ends the run
      void takeInto(std::vector<double>& flow)
      {
        flow.swap(m_flow);
        m_change = std::numeric_limits<double>::infinity();
      }

    private:
      double m_change = std::numeric_limits<double>::infinity();
      std::vector<double> m_flow;
    };

    void warnAboutUnconvergedFlow(const FlowConvergence& result, bool isStuck)
    {
      Log() << "\n";
      if (isStuck)
        Console::warn(0, "PageRank calculation did not converge: the error stopped falling at {:g} after {} iterations.", result.error, result.iterations);
      else
        Console::warn(0, "PageRank calculation did not converge after {} iterations with error {:g}.", result.iterations, result.error);
    }

  } // namespace

  FlowConvergence iterateToStationaryFlow(const Config& config, std::vector<double>& flow, const FlowStep& step)
  {
    ChangePerStep change(config.flowTolerance);
    MixingRule rule;
    FlowAcceleration acceleration;
    BestStep best;
    std::vector<double> before;
    bool mayStop = false;
    for (;;) {
      const bool isMixing = rule.isMixing();
      if (isMixing)
        before = flow;
      change.add(step(change.numSteps()));
      rule.measurePlainRate(change);

      mayStop = change.numSteps() >= config.minFlowIterations;
      if (mayStop && (change.last() <= config.flowTolerance || change.isAtFloor() || change.isStuck()))
        break;
      if (config.maxFlowIterations > 0 && change.numSteps() >= config.maxFlowIterations)
        break;

      if (!isMixing) {
        if (mayStop)
          rule.startIfSlow(change);
        continue;
      }
      best.add(change.last(), flow);
      if (rule.isStillWorthIt(change)) {
        acceleration.mix(before, flow);
      } else {
        acceleration.reset();
        best.takeInto(flow);
      }
    }

    FlowConvergence result;
    result.haveIteration = true;
    result.iterations = change.numSteps();
    result.error = change.last();
    result.converged = change.last() <= config.flowTolerance || (mayStop && change.isAtFloor());
    result.rate = rule.firstPlainRate();
    result.acceleratedIterations = rule.numMixedSteps();
    if (!result.converged)
      warnAboutUnconvergedFlow(result, mayStop && change.isStuck());
    return result;
  }

  FlowConvergence iterateToStationaryFlow(const Config& config, std::vector<double>& flow, const FlowStep& step, const FlowStepCorrection& correct)
  {
    // The correction groups the nodes by their flow, which first takes shape in some plain steps
    constexpr unsigned int kNumPlainSteps = 10;
    // How many steps to wait for the change to halve again, at the rounding floor and above it
    constexpr unsigned int kPatienceAtFloor = 5;
    constexpr unsigned int kPatience = 30;
    const double floor = std::max(config.flowTolerance, 1e3 * std::numeric_limits<double>::epsilon());

    FlowAcceleration acceleration;
    std::vector<double> before;
    std::vector<double> best = flow;
    double bestChange = std::numeric_limits<double>::infinity();
    double halvedTo = std::numeric_limits<double>::infinity();
    unsigned int halvedAt = 0;
    unsigned int numSteps = 0;
    std::vector<double> plainChanges;
    for (;;) {
      before = flow;
      const double change = step(numSteps);
      ++numSteps;
      if (numSteps <= kNumPlainSteps)
        plainChanges.push_back(change);
      if (change < bestChange) {
        bestChange = change;
        best = flow;
      }
      if (change < 0.5 * halvedTo) {
        halvedTo = change;
        halvedAt = numSteps;
      }
      const bool isAtFloor = bestChange <= floor && numSteps - halvedAt >= kPatienceAtFloor;
      const bool isAtLimit = config.maxFlowIterations > 0 && numSteps >= config.maxFlowIterations;
      if (bestChange <= config.flowTolerance || isAtFloor || isAtLimit || numSteps - halvedAt >= kPatience)
        break;
      if (numSteps < kNumPlainSteps)
        continue;
      if (change > bestChange)
        acceleration.reset(); // What it has stored can be what made the change grow
      correct(before, flow);
      acceleration.mix(before, flow);
    }
    flow.swap(best);

    FlowConvergence result;
    result.haveIteration = true;
    result.iterations = numSteps;
    result.error = bestChange;
    result.converged = bestChange <= floor;
    result.acceleratedIterations = numSteps - static_cast<unsigned int>(plainChanges.size());
    // The change of the first step says how far off the start is, and nothing about the walk
    if (plainChanges.size() > 2)
      result.rate = std::pow(plainChanges.back() / plainChanges[1], 1.0 / static_cast<double>(plainChanges.size() - 2));
    if (result.converged)
      return result;
    if (config.maxFlowIterations > 0 && numSteps >= config.maxFlowIterations) {
      warnAboutUnconvergedFlow(result, false);
      return result;
    }
    Config plainConfig = config;
    if (config.maxFlowIterations > 0)
      plainConfig.maxFlowIterations -= numSteps;
    result = iterateToStationaryFlow(plainConfig, flow, step);
    result.iterations += numSteps;
    return result;
  }

  FlowConvergence iterateTeleportingFlow(const Config& config, std::vector<double>& flow, double teleportationProbability, const TeleportingFlowStep& step)
  {
    double alpha = teleportationProbability;
    double beta = 1.0 - alpha;
    double err = 0.0;

    // The perturbation only steers the iteration. The recorded link flow is scaled by the
    // configured rate.
    return iterateToStationaryFlow(config, flow, [&](unsigned int iteration) {
      const double oldErr = err;
      err = step(iteration, alpha, beta);

      // Perturb the system if equilibrium, but keep alpha a probability
      if (std::abs(err - oldErr) < 1e-17) {
        alpha = std::min(alpha + 1.0e-12, 1.0);
        beta = 1.0 - alpha;
      }
      return err;
    });
  }

} // namespace flow
} // namespace infomap
