/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCalculatorIteration.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../io/Config.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace infomap {
namespace detail {

  namespace {

    // Anderson acceleration (type II) of the power iteration toward the stationary flow.
    // A power iteration shrinks its error by the step's second-largest eigenvalue each
    // time. Under --regularized on a state network that can be 0.998 or more: the prior
    // on a higher-order network teleports with probability about 1.4e-3 over the out-
    // degree on wikispeedia, so its walk almost only follows its links, and the plain
    // iteration took 21,953 steps to converge. This replaces each step's result by the
    // combination of the last few results whose changes cancel best, which removes the slowest modes: wikispeedia then converges
    // in a few hundred steps. Each step costs a few vector passes on top of the walk.
    class FlowAcceleration {
    public:
      // `x` is the flow a step read and `g` the flow it wrote; `g` becomes the mix.
      void mix(const std::vector<double>& x, std::vector<double>& g)
      {
        const std::size_t n = g.size();
        m_fPrev.resize(n);
        m_gPrev.resize(n);
        if (!m_haveLast) {
          // The first step only records f = g - x and g: a change needs two of each.
          // The stored changes start as zeros, which add nothing to the sums below.
          for (std::size_t i = 0; i < n; ++i) {
            m_fPrev[i] = g[i] - x[i];
            m_gPrev[i] = g[i];
          }
          m_dF.assign(n * kMemory, 0.0);
          m_dG.assign(n * kMemory, 0.0);
          m_haveLast = true;
          return;
        }

        const unsigned int slot = m_next;
        m_next = (m_next + 1) % kMemory;
        // Pass a copy: binding kMemory itself to std::min's const& odr-uses it, and
        // C++14 (igraph builds the sources as C++14) then needs an out-of-class definition.
        m_cols = std::min(m_cols + 1, static_cast<unsigned int>(kMemory));

        // One pass over the flow for everything the least squares below needs: this
        // step's changes of f and g, the new change of f times every stored one (the new
        // row of the Gram matrix), and every stored change of f times f (the right-hand
        // side). The loops run over all kMemory stored changes, used or not, and through
        // plain pointers: with a fixed count the compiler keeps the running sums in
        // registers and adds them side by side.
        const double* const xs = x.data();
        double* const gs = g.data();
        double* const fPrev = m_fPrev.data();
        double* const gPrev = m_gPrev.data();
        double* const dF = m_dF.data();
        double* const dG = m_dG.data();
        std::array<double, kMemory> gramRow {};
        std::array<double, kMemory> rhs {};
        double sumG = 0.0;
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
        for (unsigned int k = 0; k < m_cols; ++k) {
          m_gram[slot][k] = m_gram[k][slot] = gramRow[k];
        }

        // Least squares: the weights gamma minimizing |f - dF gamma|, from the Gram
        // matrix with a little ridge so near-parallel columns stay solvable.
        std::array<std::array<double, kMemory + 1>, kMemory> a {};
        double trace = 0.0;
        for (unsigned int r = 0; r < m_cols; ++r) {
          trace += m_gram[r][r];
        }
        for (unsigned int r = 0; r < m_cols; ++r) {
          for (unsigned int c = 0; c < m_cols; ++c) {
            a[r][c] = m_gram[r][c];
          }
          a[r][r] += 1e-10 * trace / m_cols;
          a[r][m_cols] = rhs[r];
        }
        std::array<double, kMemory> gamma {};
        if (!solve(a, gamma)) {
          reset();
          return;
        }

        // Keep the mix a flow: no negative entries, the step's own total. The weights of
        // unused stored changes are zero.
        double sum = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
          const double* const stored = dG + i * kMemory;
          double v = gs[i];
          for (unsigned int k = 0; k < kMemory; ++k) {
            v -= gamma[k] * stored[k];
          }
          v = std::max(0.0, v);
          gs[i] = v;
          sum += v;
        }
        if (!(sum > 0.0)) {
          g = m_gPrev;
          reset();
          return;
        }
        const double scale = sumG / sum;
        for (std::size_t i = 0; i < n; ++i) {
          gs[i] *= scale;
        }
      }

      void reset() noexcept
      {
        m_cols = 0;
        m_next = 0;
        m_haveLast = false;
      }

    private:
      static constexpr unsigned int kMemory = 8;

      // Gaussian elimination with partial pivoting on the m_cols x (m_cols + 1) system.
      bool solve(std::array<std::array<double, kMemory + 1>, kMemory>& a, std::array<double, kMemory>& x) const noexcept
      {
        const unsigned int m = m_cols;
        for (unsigned int c = 0; c < m; ++c) {
          unsigned int pivot = c;
          for (unsigned int r = c + 1; r < m; ++r) {
            if (std::abs(a[r][c]) > std::abs(a[pivot][c])) {
              pivot = r;
            }
          }
          if (!(std::abs(a[pivot][c]) > 0.0)) {
            return false;
          }
          std::swap(a[c], a[pivot]);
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

  } // namespace

  FlowIteration iterateToStationaryFlow(const Config& config, std::vector<double>& flow, const FlowStep& step)
  {
    // At or below the rounding floor, a change that has not halved in kFloorWindow steps
    // has converged. Anywhere, one that has not fallen 1% in kStuckWindow steps is stuck.
    const double floor = std::max(config.flowTolerance, 1e3 * std::numeric_limits<double>::epsilon());
    constexpr unsigned int kFloorWindow = 50;
    constexpr unsigned int kStuckWindow = 1000;

    // Mixing starts on a slow iteration, one whose change shrinks by less than 5% per
    // step: a fast one converges in a few hundred plain steps, cheaper than mixing them.
    constexpr double kSlowRate = 0.95;
    constexpr unsigned int kRateWindow = 10;

    // A mixed step costs about two plain steps, so mixing pays only while one mixed
    // step shrinks the change as much as two plain steps would. Each kMixWindow mixed
    // steps, their rate is compared with the plain rate measured last; mixing that is
    // worth less stops. On web-NotreDame at teleportation 0.01 it is worth 0.7 plain
    // steps. That plain rate dates from before the mixing, when the plain
    // iteration was at its fastest, so the comparison can stop mixing that would pay.
    // The plain steps that follow measure the rate afresh, and mixing starts again
    // once its last measured rate is worth kResumeWorth of them.
    constexpr double kMixCost = 2.0;
    constexpr double kResumeWorth = 1.5 * kMixCost;
    constexpr unsigned int kMixWindow = 50;

    // How many steps at `plainRate` shrink the change as much as one at `mixedRate`.
    const auto worth = [](double mixedRate, double plainRate) {
      if (!(mixedRate < 1.0)) {
        return 0.0;
      }
      if (!(plainRate < 1.0) || !(mixedRate > 0.0)) {
        return std::numeric_limits<double>::infinity();
      }
      return std::log(mixedRate) / std::log(plainRate);
    };

    FlowAcceleration acceleration;
    std::vector<double> before;
    std::vector<double> errors;
    bool mixing = false;
    unsigned int acceleratedIterations = 0;
    // The flow the next step reads is a mix, or the start: its change then says
    // nothing about the plain rate.
    bool readsMix = true;
    unsigned int plainRun = 0;
    unsigned int mixRun = 0;
    double plainRate = std::numeric_limits<double>::quiet_NaN();
    double mixedRate = std::numeric_limits<double>::quiet_NaN();
    double rate = std::numeric_limits<double>::quiet_NaN();
    unsigned int iterations = 0;
    double err = 0.0;
    double halvedTo = std::numeric_limits<double>::infinity();
    double fellTo = std::numeric_limits<double>::infinity();
    unsigned int halvedAt = 0;
    unsigned int fellAt = 0;
    bool atFloor = false;
    bool stuck = false;
    for (;;) {
      const bool mixThisStep = mixing;
      if (mixThisStep) {
        before = flow;
      }
      err = step(iterations);
      errors.push_back(err);
      ++iterations;
      // The plain rate is measured over the last kRateWindow steps that each read the
      // previous step's own result (fewer at the start), and above the floor, where
      // rounding has not yet flattened the decay. The reported rate is the one from
      // before any mixing.
      plainRun = readsMix ? 0 : plainRun + 1;
      const bool aboveFloor = err > 1e3 * floor;
      if (plainRun > 0 && aboveFloor) {
        const std::size_t window = std::min<std::size_t>(kRateWindow, plainRun);
        const double earlier = errors[errors.size() - 1 - window];
        if (earlier > 0.0) {
          plainRate = std::pow(err / earlier, 1.0 / static_cast<double>(window));
          if (!mixing && acceleratedIterations == 0) {
            rate = plainRate;
          }
        }
      }
      if (err < 0.5 * halvedTo) {
        halvedTo = err;
        halvedAt = iterations;
      }
      if (err < 0.99 * fellTo) {
        fellTo = err;
        fellAt = iterations;
      }
      if (iterations >= config.minFlowIterations) {
        atFloor = err <= floor && iterations - halvedAt >= kFloorWindow;
        stuck = iterations - fellAt >= kStuckWindow;
        if (err <= config.flowTolerance || atFloor || stuck) {
          break;
        }
      }
      if (config.maxFlowIterations > 0 && iterations >= config.maxFlowIterations) {
        break;
      }
      if (mixThisStep) {
        ++mixRun;
        if (mixRun % kMixWindow == 0 && aboveFloor) {
          const double earlier = errors[errors.size() - 1 - kMixWindow];
          mixedRate = std::pow(err / earlier, 1.0 / static_cast<double>(kMixWindow));
          if (worth(mixedRate, plainRate) < kMixCost) {
            mixing = false;
            acceleration.reset();
          }
        }
        if (mixing) {
          acceleration.mix(before, flow);
          ++acceleratedIterations;
        }
      } else if (iterations >= config.minFlowIterations && plainRun >= kRateWindow && aboveFloor) {
        mixing = std::isnan(mixedRate) ? plainRate > kSlowRate : worth(mixedRate, plainRate) >= kResumeWorth;
        mixRun = 0;
      }
      readsMix = mixThisStep && mixing;
    }

    const bool converged = err <= config.flowTolerance || atFloor;
    if (!converged) {
      Log() << "\n";
      if (stuck) {
        Console::warn(0, "PageRank calculation did not converge: the error stopped falling at {:g} after {} iterations.", err, iterations);
      } else {
        Console::warn(0, "PageRank calculation did not converge after {} iterations with error {:g}.", iterations, err);
      }
    }
    FlowIteration result;
    result.iterations = iterations;
    result.error = err;
    result.converged = converged;
    result.rate = rate;
    result.acceleratedIterations = acceleratedIterations;
    return result;
  }

  FlowIteration iterateTeleportingFlow(const Config& config, std::vector<double>& flow, double teleportationProbability, const TeleportingFlowStep& step)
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

} // namespace detail
} // namespace infomap
