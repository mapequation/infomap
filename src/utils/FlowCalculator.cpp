/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowCalculator.h"
#include "../utils/Log.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../utils/infomath.h"
#include "../core/StateNetwork.h"
#include "../io/InfomapError.h"
#include <array>
#include <iterator>
#include <cmath>
#include <numeric>
#include <limits>
#include <algorithm>
#include <functional>
#include <stdexcept>
#include <unordered_map>

namespace infomap {

namespace {

#if !INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  const char* regularizedMultilayerFeatureError()
  {
    return "Regularized multilayer flow requires building with FEATURES=regularized-multilayer.";
  }
#endif

  // Converged means the error is within tolerance, not merely that the loop stopped
  // before the iteration limit. The two differ whenever the last allowed iteration is
  // the one that reaches tolerance: that was reported as a failure, with a warning to
  // match, while the error sat at 0. Shared by every power iteration in this file,
  // because the predicate existed in three copies and fixing one left the regularized
  // model exporting the old answer (#899).
  bool errorWithinFlowTolerance(const Config& config, double err) noexcept
  {
    return err <= config.flowTolerance;
  }

  // Anderson acceleration (type II) of the power iteration toward the stationary flow.
  // A power iteration shrinks its error by the step's second-largest eigenvalue each
  // time. Under --regularized on a state network that can be 0.998 or more: the prior
  // on a higher-order network teleports with probability about 1.4e-3 over the out-
  // degree on wikispeedia, so its walk almost only follows its links, and the plain
  // iteration took 21,953 steps to converge (#1353). This
  // replaces each step's result by the combination of the last few results whose
  // changes cancel best, which removes the slowest modes: wikispeedia then converges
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
    // per stored change, a mixed step cost five plain steps (#1478).
    std::vector<double> m_dF, m_dG;
    std::array<std::array<double, kMemory>, kMemory> m_gram {};
    unsigned int m_cols = 0;
    unsigned int m_next = 0;
    bool m_haveLast = false;
  };

  struct FlowIteration {
    unsigned int iterations;
    double error;
    bool converged;
    // The plain iteration's change shrank by this factor per step: an estimate of the
    // walk's second-largest eigenvalue, so how slowly it mixes. NaN if never measured.
    double rate;
    // How many steps had their result mixed with earlier ones.
    unsigned int acceleratedIterations;
  };

  // Iterate a flow step to its stationary flow. `step(iteration)` reads `flow`, writes
  // the next flow into it and returns the L1 change. The iteration stops when the
  // change is within --flow-tolerance, or when rounding stops it from falling further:
  // that floor lies between 1e-15 and 1e-13 on the benchmark networks, above the
  // default tolerance on some of them (#1353). Only --max-flow-iterations, when set,
  // caps the count. The last step is never mixed, so `flow` is what the step itself
  // wrote, as before.
  template <typename Step>
  FlowIteration iterateToStationaryFlow(const Config& config, std::vector<double>& flow, Step&& step)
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
    // steps (#1478). That plain rate dates from before the mixing, when the plain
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
    while (true) {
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
        if (errorWithinFlowTolerance(config, err) || atFloor || stuck) {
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

    const bool converged = errorWithinFlowTolerance(config, err) || atFloor;
    if (!converged) {
      Log() << "\n";
      if (stuck) {
        Console::warn(0, "PageRank calculation did not converge: the error stopped falling at {:g} after {} iterations.", err, iterations);
      } else {
        Console::warn(0, "PageRank calculation did not converge after {} iterations with error {:g}.", iterations, err);
      }
    }
    return { iterations, err, converged, rate, acceleratedIterations };
  }

} // namespace

template <typename T>
inline void normalize(std::vector<T>& v, const T sum) noexcept
{
  // A zero or non-finite total has no meaningful normalization. Leaving the
  // vector untouched keeps the degenerate state recognizable (an all-zero
  // distribution) instead of turning every entry into NaN, and
  // InfomapBase::RunSession::checkFlowPostCondition -- run after initNetwork on
  // the run path -- reports it with context.
  if (sum == T {} || !std::isfinite(sum))
    return;
  for (auto& numerator : v) {
    numerator /= sum;
  }
}

template <typename T>
inline void normalize(std::vector<T>& v) noexcept
{
  const auto sum = std::accumulate(cbegin(v), cend(v), T {});
  normalize(v, sum);
}

namespace {

  // The step probabilities of a walk by target node. A step then only reads scattered
  // memory, where a pass over the links by source also writes to it, and the targets can
  // be shared between threads. Eight targets with the same number of links are summed side
  // by side: the processor works on several sums at once, and the length of the loop is
  // the same from one group to the next. The links of a target keep their order, so the
  // sum at each node, rounding included, does not depend on the grouping or the threads.
  class StepsByTarget {
  public:
    StepsByTarget(const std::vector<detail::FlowLink>& links, unsigned int numNodes)
        : StepsByTarget(links.size(), numNodes, [&links](auto&& f) {
            for (const auto& link : links) {
              f(link.source, link.target, link.flow);
            }
          })
    {
    }

    // forEachLink calls its argument with the source, target and value of each link
    template <typename ForEachLink>
    StepsByTarget(std::size_t numLinks, unsigned int numNodes, const ForEachLink& forEachLink)
        : m_sources(numLinks), m_probabilities(numLinks)
    {
      std::vector<unsigned int> degree(numNodes, 0);
      forEachLink([&](unsigned int, unsigned int target, double) { ++degree[target]; });
      groupTargets(degree);

      // Where the next link of each target goes, and how far it is to the one after it
      std::vector<unsigned int> next(numNodes, 0);
      std::vector<unsigned char> stride(numNodes, 1);
      for (const auto& group : m_groups) {
        for (unsigned int lane = 0; lane < group.numTargets; ++lane) {
          const auto target = m_targets[group.firstTarget + lane];
          next[target] = group.firstLink + lane;
          stride[target] = static_cast<unsigned char>(group.numTargets);
        }
      }
      forEachLink([&](unsigned int source, unsigned int target, double value) {
        const auto position = next[target];
        next[target] += stride[target];
        m_sources[position] = source;
        m_probabilities[position] = value;
      });
    }

    // Add the flow along each link to y at its target: addFlow(sum, source, step probability)
    // adds it to the sum. The caller writes that addition, since on processors with fused
    // multiply-add Clang rounds a product and a sum once in one expression and twice in two.
    // GCC may round them once in both cases.
    template <typename AddFlow>
    void addStep(std::vector<double>& y, AddFlow addFlow) const noexcept
    {
      const auto numGroups = static_cast<int>(m_groups.size());
#ifdef _OPENMP
#pragma omp parallel for schedule(guided, 16) if (m_sources.size() > kMinLinksInParallel)
#endif
      for (int i = 0; i < numGroups; ++i) {
        const auto& group = m_groups[i];
        if (group.numTargets == kLanes) {
          addToTargets<kLanes>(group, y, addFlow);
        } else {
          addToTargets<1>(group, y, addFlow);
        }
      }
    }

    // Below this, waking the threads costs more than the step.
    static constexpr std::size_t kMinLinksInParallel = 50000;

  private:
    static constexpr unsigned int kLanes = 8;

    // One or kLanes targets with the same number of links, which lie interleaved: the
    // first link of each target, then the second of each
    struct Group {
      unsigned int firstLink;
      unsigned int firstTarget;
      unsigned int numLinksPerTarget;
      unsigned int numTargets;
    };

    template <unsigned int NumTargets, typename AddFlow>
    void addToTargets(const Group& group, std::vector<double>& y, const AddFlow& addFlow) const noexcept
    {
      const unsigned int* targets = &m_targets[group.firstTarget];
      const unsigned int* source = &m_sources[group.firstLink];
      const double* probability = &m_probabilities[group.firstLink];
      std::array<double, NumTargets> sum;
      for (unsigned int lane = 0; lane < NumTargets; ++lane) {
        sum[lane] = y[targets[lane]];
      }
      for (unsigned int i = 0; i < group.numLinksPerTarget; ++i) {
        for (unsigned int lane = 0; lane < NumTargets; ++lane) {
          addFlow(sum[lane], source[lane], probability[lane]);
        }
        source += NumTargets;
        probability += NumTargets;
      }
      for (unsigned int lane = 0; lane < NumTargets; ++lane) {
        y[targets[lane]] = sum[lane];
      }
    }

    // Order the targets by their number of links, those without links left out
    void groupTargets(const std::vector<unsigned int>& degree)
    {
      const auto numNodes = static_cast<unsigned int>(degree.size());
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (degree[i] > 0)
          m_targets.push_back(i);
      }
      std::stable_sort(begin(m_targets), end(m_targets), [&](unsigned int a, unsigned int b) { return degree[a] < degree[b]; });

      const auto numTargets = static_cast<unsigned int>(m_targets.size());
      unsigned int firstLink = 0;
      for (unsigned int i = 0; i < numTargets;) {
        const auto numLinks = degree[m_targets[i]];
        const bool isFull = i + kLanes <= numTargets && degree[m_targets[i + kLanes - 1]] == numLinks;
        m_groups.push_back({ firstLink, i, numLinks, isFull ? kLanes : 1 });
        firstLink += m_groups.back().numTargets * numLinks;
        i += m_groups.back().numTargets;
      }
    }

    std::vector<unsigned int> m_targets;
    std::vector<Group> m_groups;
    std::vector<unsigned int> m_sources;
    std::vector<double> m_probabilities;
  };

  // The directed flow reads the links in one of two forms. Each holds a value per link: its
  // weight to begin with, its step probability once divided by the out-weight of its
  // source, and its flow at the end.

  // Links listed one by one
  struct ListedLinks {
    std::vector<detail::FlowLink>& links;

    // Add the value of each link to y at its target, or at its source
    void addValues(std::vector<double>& y, bool atTarget) const noexcept
    {
      for (const auto& link : links) {
        auto toNode = atTarget ? link.target : link.source;
        y[toNode] += link.flow;
      }
    }

    void divideBySource(const std::vector<double>& divisor) noexcept
    {
      for (auto& link : links) {
        if (divisor[link.source] > 0) {
          link.flow /= divisor[link.source];
        }
      }
    }

    // The step y += factor * (the value of each link times x at its source), as a function
    // of x, factor and y
    auto stepper(unsigned int numNodes) const
    {
      return [steps = StepsByTarget(links, numNodes)](const std::vector<double>& x, double factor, std::vector<double>& y) {
        steps.addStep(y, [&x, factor](double& sum, unsigned int source, double probability) {
          const double flow = factor * probability * x[source];
          sum += flow;
        });
      };
    }

    void addStepDividedBy(const std::vector<double>& x, double divisor, std::vector<double>& y) const noexcept
    {
      for (const auto& link : links) {
        y[link.target] += link.flow * x[link.source] / divisor;
      }
    }

    void multiplyBySource(const std::vector<double>& x, double factor, double divisor) noexcept
    {
      for (auto& link : links) {
        link.flow *= factor * x[link.source] / divisor;
      }
    }
  };

  // Links in factored form (StateNetwork::ImplicitLinks), which are not listed: the links
  // to the targets of an intra-layer link u -> t come from u, with its intra value times the
  // weight, and from every state node of u's physical node, with its relax value times it.
  struct FactoredLinks {
    const StateNetwork::ImplicitLinks& links;
    std::vector<double>& intra;
    std::vector<double>& relax;

    // Add to y[t], for every link s -> t, its value times x[s] times factor, with one for a
    // missing x. Summing the relax values once per physical node leaves one pass over the
    // intra-layer links.
    void addAlongLinks(const std::vector<double>* x, double factor, std::vector<double>& y) const noexcept
    {
      const unsigned int numGroups = links.numGroups();
      for (unsigned int group = 0; group < numGroups; ++group) {
        const unsigned int groupBegin = links.groupOffsets[group];
        const unsigned int groupEnd = links.groupOffsets[group + 1];
        double relaxSum = 0.0;
        for (unsigned int i = groupBegin; i < groupEnd; ++i) {
          const unsigned int s = links.groupNodes[i];
          relaxSum += x ? relax[s] * (*x)[s] : relax[s];
        }
        for (unsigned int i = groupBegin; i < groupEnd; ++i) {
          const unsigned int u = links.groupNodes[i];
          const double scale = factor * (relaxSum + (x ? intra[u] * (*x)[u] : intra[u]));
          if (scale == 0.0)
            continue;
          for (unsigned int e = links.offsets[u]; e < links.offsets[u + 1]; ++e) {
            y[links.targets[e]] += scale * links.weights[e];
          }
        }
      }
    }

    void addValues(std::vector<double>& y, bool atTarget) const noexcept
    {
      if (atTarget) {
        addAlongLinks(nullptr, 1.0, y);
        return;
      }
      for (unsigned int s = 0; s < links.numNodes(); ++s) {
        y[s] += links.sumFrom(s, relax[s], intra[s]);
      }
    }

    void divideBySource(const std::vector<double>& divisor) noexcept
    {
      for (unsigned int s = 0; s < links.numNodes(); ++s) {
        if (divisor[s] > 0) {
          intra[s] /= divisor[s];
          relax[s] /= divisor[s];
        }
      }
    }

    // The same sums as addAlongLinks: each target has its links in the order of the pass there,
    // by physical node. They are the same to the last bit unless GCC uses fused multiply-add,
    // which it may do for other products here than there.
    auto stepper(unsigned int numNodes) const
    {
      const auto forEachLink = [this](auto&& f) {
        for (const auto u : links.groupNodes) {
          for (unsigned int e = links.offsets[u]; e < links.offsets[u + 1]; ++e) {
            f(u, links.targets[e], links.weights[e]);
          }
        }
      };
      return [this, steps = StepsByTarget(links.targets.size(), numNodes, forEachLink), scale = std::vector<double>(numNodes, 0.0)](const std::vector<double>& x, double factor, std::vector<double>& y) mutable {
        const auto numGroups = static_cast<int>(links.numGroups());
#ifdef _OPENMP
#pragma omp parallel for schedule(static) if (links.targets.size() > StepsByTarget::kMinLinksInParallel)
#endif
        for (int group = 0; group < numGroups; ++group) {
          double relaxSum = 0.0;
          for (unsigned int i = links.groupOffsets[group]; i < links.groupOffsets[group + 1]; ++i) {
            const unsigned int s = links.groupNodes[i];
            const double relaxFlow = relax[s] * x[s];
            relaxSum += relaxFlow;
          }
          for (unsigned int i = links.groupOffsets[group]; i < links.groupOffsets[group + 1]; ++i) {
            const unsigned int u = links.groupNodes[i];
            const double intraFlow = intra[u] * x[u];
            scale[u] = factor * (relaxSum + intraFlow);
          }
        }
        steps.addStep(y, [values = scale.data()](double& sum, unsigned int source, double weight) { sum += values[source] * weight; });
      };
    }

    void addStepDividedBy(const std::vector<double>& x, double divisor, std::vector<double>& y) const noexcept
    {
      addAlongLinks(&x, 1.0 / divisor, y);
    }

    void multiplyBySource(const std::vector<double>& x, double factor, double divisor) noexcept
    {
      for (unsigned int s = 0; s < links.numNodes(); ++s) {
        const double sourceFlow = factor * x[s] / divisor;
        intra[s] *= sourceFlow;
        relax[s] *= sourceFlow;
      }
    }
  };

} // namespace

FlowCalculator::FlowCalculator(StateNetwork& network, const Config& config)
    : numNodes(network.numNodes())
{
  // Prepare data in sequence containers for fast access of individual elements
  nodeFlow.assign(numNodes, 0.0);
  nodeTeleportWeights.assign(numNodes, 0.0); // Fraction of teleportation flow landing on node i

  nodeOutDegree.assign(numNodes, 0);
  sumLinkOutWeight.assign(numNodes, 0.0);

  network.ensureFinalized(); // CSR is the consumed link store; build it if needed

  if (network.haveImplicitLinks()) {
    // Only the directed model's flow is worked out on the factored form. Every other
    // model reads the links one by one, so they are listed for it first.
    const bool relaxToSelf = config.isMultilayerNetwork() && config.multilayerRelaxToSelf;
    if (config.flowModel == FlowModel::directed && !config.regularized && !network.isBipartite() && !relaxToSelf) {
      calcDirectedImplicitFlow(network, config);
      finalize(network, config, false);
      return;
    }
    network.materializeImplicitLinks();
    network.ensureFinalized();
  }

  nodeIndices.resize(numNodes);
  if (network.isBipartite() || config.flowModel != FlowModel::directed) {
    // Preserve node order
    std::iota(begin(nodeIndices), end(nodeIndices), 0);

    if (network.isBipartite()) {
      // The nodes are in id order, so the start index is the number of nodes with a
      // smaller id. Looking the start id up instead gave index 0 when no node has that
      // exact id, which made every node a feature node.
      const auto& nodes = network.nodes();
      bipartiteStartIndex = static_cast<unsigned int>(std::distance(nodes.begin(), nodes.lower_bound(network.bipartiteStartId())));
    }
  } else {
    // Store dangling nodes out-of-order,
    // with dangling nodes first to optimize calculation of dangling rank
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (network.isDangling(i)) ++nonDanglingStartIndex;
    }
    unsigned int nextDangling = 0;
    unsigned int nextNonDangling = nonDanglingStartIndex;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeIndices[i] = network.isDangling(i) ? nextDangling++ : nextNonDangling++;
    }
  }

  flowLinks.resize(network.numLinks(), { 0, 0, 0.0 });

  if (network.isBipartite()) {
    const auto bipartiteStartId = network.bipartiteStartId();

    for (unsigned int s = 0; s < numNodes; ++s) {
      const auto sourceIsFeature = network.nodeId(s) >= bipartiteStartId;
      if (sourceIsFeature) continue;
      bipartiteLinkStartIndex += network.outDegree(s);
    }
  }

  unsigned int linkIndex = 0;
  unsigned int featureLinkIndex = bipartiteLinkStartIndex; // bipartite case

  // The link-weight totals are summed here from the links this flow reads, per source
  // node first, so they agree with those links. The network's own totals are running
  // sums, which keep the rounding of every added and removed link: after remove_link
  // they can differ from the links held, and over tens of millions of fractional
  // weights they drift by about 1e-10.
  std::vector<double> linkWeightBySource(numNodes, 0.0);
  double sumSelfLinkWeight = 0.0;

  // CSR iterates links in (source, target) id order, identical to the nested
  // map, so flowLinks indices match. Translate CSR index -> FlowCalculator
  // internal index (the directed model reorders dangling nodes first).
  network.forEachLink([&](unsigned int srcIdx, unsigned int tgtIdx, double linkWeight, double&) {
    const auto sourceId = network.nodeId(srcIdx);
    const auto targetId = network.nodeId(tgtIdx);
    const auto sourceIndex = nodeIndices[srcIdx];
    const auto targetIndex = nodeIndices[tgtIdx];

    // The parser checks this for the *Bipartite section only, so links from a *Links
    // section or the API reach here unchecked. A link inside one side breaks the flow
    // below, which takes every link to cross: directed --bipartite-teleportation
    // diverged to a total node flow of 1.7e27 (#1190).
    if (network.isBipartite() && (sourceId >= network.bipartiteStartId()) == (targetId >= network.bipartiteStartId())) {
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("Link {} -> {} does not cross bipartite start id {}. In a bipartite network every "
                                                "link connects a node below the start id to a node at or above it."),
                                     sourceId,
                                     targetId,
                                     network.bipartiteStartId()));
    }

    ++nodeOutDegree[sourceIndex];
    sumLinkOutWeight[sourceIndex] += linkWeight;
    linkWeightBySource[sourceIndex] += linkWeight;
    nodeFlow[sourceIndex] += linkWeight;

    if (network.isBipartite() && sourceId >= network.bipartiteStartId()) {
      // Link from feature node to ordinary node
      flowLinks[featureLinkIndex].source = sourceIndex;
      flowLinks[featureLinkIndex].target = targetIndex;
      flowLinks[featureLinkIndex].flow = linkWeight;
      ++featureLinkIndex;
    } else {
      // Ordinary link, or unipartite
      flowLinks[linkIndex].source = sourceIndex;
      flowLinks[linkIndex].target = targetIndex;
      flowLinks[linkIndex].flow = linkWeight;
      ++linkIndex;
    }

    if (sourceIndex != targetIndex) {
      if (config.isUndirectedFlow()) {
        ++nodeOutDegree[targetIndex];
        sumLinkOutWeight[targetIndex] += linkWeight;
      }
      if (config.flowModel != FlowModel::outdirdir) {
        nodeFlow[targetIndex] += linkWeight;
      }
    } else {
      sumSelfLinkWeight += linkWeight;
    }
  });

  sumLinkWeight = std::accumulate(cbegin(linkWeightBySource), cend(linkWeightBySource), 0.0);
  // Self-links count once, as directed links.
  sumWeightedDegree = 2 * sumLinkWeight - sumSelfLinkWeight;
  normalize(nodeFlow, sumWeightedDegree);

  // The directed model normally finds the dangling nodes as a prefix of nodeFlow,
  // having ordered them first above. Bipartite input keeps the network's node order,
  // since the feature side is identified by an index range, so nonDanglingStartIndex
  // stays 0 and their positions have to be collected here instead -- out-degree is
  // only known now that the links have been counted.
  if (network.isBipartite() && config.flowModel == FlowModel::directed) {
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (nodeOutDegree[i] == 0) {
        danglingIndices.push_back(i);
      }
    }
  }

  bool normalizeNodeFlow = false;

  switch (config.flowModel) {
  case FlowModel::undirected:
    if (config.regularized) {
      if (config.isMultilayerNetwork()) {
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
        calcUndirectedRegularizedMultilayerFlow(network, config);
#else
        throw std::runtime_error(regularizedMultilayerFeatureError());
#endif
      } else {
        calcUndirectedRegularizedFlow(network, config);
      }
    } else {
      calcUndirectedFlow();
    }
    break;
  case FlowModel::directed:
    if (network.isBipartite() && config.bipartiteTeleportation) {
      // The two-step walk needs a step back: the option's second half sends flow from
      // the feature side to the primary side along explicit feature -> primary links.
      // A canonical bipartite file has none -- every link runs primary -> feature -- so
      // that half is a no-op and what comes out is not this flow model. Depending on the
      // teleportation flags it was zero flow, NaN, or, with --to-nodes, the uniform
      // teleport distribution with a plausible codelength and no warning: flow that
      // ignores the network entirely (#899). Refused with the precondition named.
      if (bipartiteLinkStartIndex == flowLinks.size()) {
        throw InfomapError(ExitCode::InputError,
                           fmt::format(FMT_STRING("--bipartite-teleportation needs links from the feature side back to the "
                                                  "primary side, and all {} links in this network run from the primary side "
                                                  "to the feature side. Without them the second step of the two-step walk "
                                                  "has nothing to follow and the resulting flow does not describe the "
                                                  "network. Drop --bipartite-teleportation to use the two-step projection "
                                                  "instead, which handles this input."),
                                       flowLinks.size()));
      }
      calcDirectedBipartiteFlow(network, config);
    } else {
      if (config.regularized) {
        if (config.isMultilayerNetwork()) {
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
          calcDirectedRegularizedMultilayerFlow(network, config);
#else
          throw std::runtime_error(regularizedMultilayerFeatureError());
#endif
        } else {
          calcDirectedRegularizedFlow(network, config);
        }
      } else if (config.isMultilayerNetwork() && config.multilayerRelaxToSelf) {
        calcDirectedRelaxToSelfFlow(network, config);
      } else {
        calcDirectedFlow(network, config, ListedLinks { flowLinks });
      }
    }
    break;
  case FlowModel::undirdir:
  case FlowModel::outdirdir:
    calcDirdirFlow(config);
    normalizeNodeFlow = true;
    break;
  case FlowModel::rawdir:
    calcRawdirFlow();
    normalizeNodeFlow = true;
    break;
  case FlowModel::precomputed:
    usePrecomputedFlow(network, config);
    normalizeNodeFlow = true;
    break;
  }

  finalize(network, config, normalizeNodeFlow);
}

void FlowCalculator::addFlowNote(const std::string& note)
{
  m_flowNotes.push_back(note);
}

void FlowCalculator::recordPageRank(unsigned int iterations, double error, bool converged, double rate, unsigned int acceleratedIterations) noexcept
{
  m_havePageRank = true;
  m_pageRankIterations = iterations;
  m_pageRankError = error;
  m_pageRankConverged = converged;
  m_pageRankRate = rate;
  m_pageRankAcceleratedIterations = acceleratedIterations;
}

void FlowCalculator::calcUndirectedFlow() noexcept
{
  m_flowMethod = "undirected links";

  // Flow is outgoing transition probability times source node flow
  // = w_ij / s_ij * s_ij / sum(s_ij) = w_ij / sum(s_ij)
  // Count twice for non-loops to cover flow in both directions
  // Assuming convention to treat self-links as directed

  for (auto& link : flowLinks) {
    link.flow /= sumWeightedDegree;
    if (link.source != link.target) {
      link.flow *= 2;
    }
  }
}

void FlowCalculator::calcDirdirFlow(const Config& config) noexcept
{
  m_flowMethod = config.flowModel == FlowModel::outdirdir ? "ingoing links only" : "undirected steady state, directed links";

  // Take one last power iteration
  const std::vector<double> nodeFlowSteadyState(nodeFlow);
  nodeFlow.assign(numNodes, 0.0);

  for (const auto& link : flowLinks) {
    nodeFlow[link.target] += nodeFlowSteadyState[link.source] * link.flow / sumLinkOutWeight[link.source];
  }

  double sumNodeFlow = std::accumulate(cbegin(nodeFlow), cend(nodeFlow), 0.0);

  // Update link data to represent flow instead of weight
  for (auto& link : flowLinks) {
    link.flow *= nodeFlowSteadyState[link.source] / sumLinkOutWeight[link.source] / sumNodeFlow;
  }
}

void FlowCalculator::calcRawdirFlow() noexcept
{
  m_flowMethod = "directed links with raw flow";
  addFlowNote(fmt::format(FMT_STRING("Total link weight {:g}"), sumLinkWeight));

  // Treat the link weights as flow (after global normalization) and
  // do one power iteration to set the node flow
  nodeFlow.assign(numNodes, 0.0);

  for (auto& link : flowLinks) {
    link.flow /= sumLinkWeight;
    nodeFlow[link.target] += link.flow;
  }
}

void FlowCalculator::usePrecomputedFlow(const StateNetwork& network, const Config&)
{
  m_flowMethod = "precomputed directed flow";
  addFlowNote(fmt::format(FMT_STRING("Total link flow {:g}"), sumLinkWeight));

  if (network.haveFileInput()) {
    if (network.haveMemoryInput() && !network.haveStateNodeWeights()) {
      throw InfomapError(ExitCode::InputError, "Missing node flow in input data. Should be passed as a third field under a *States section.");
    }
    if (!network.haveMemoryInput() && !network.haveNodeWeights()) {
      throw InfomapError(ExitCode::InputError, "Missing node flow in input data. Should be passed as a third field under a *Vertices section.");
    }
  }

  // Treat the link weights as flow
  nodeFlow.assign(numNodes, 0.0);
  double sumFlow = 0.0;

  forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
    nodeFlow[nodeIndex] = node.weight;
    sumFlow += node.weight;
  });
  addFlowNote(fmt::format(FMT_STRING("Total node flow {:g}"), sumFlow));

  if (infomath::isEqual(sumFlow, 0)) {
    throw InfomapError(ExitCode::InputError, "Missing node flow. Set it on the node weight property.");
  }
  if (!infomath::isEqual(sumFlow, 1)) {
    if (infomath::isEqual(sumFlow, numNodes) && infomath::isEqual(nodeFlow[0], 1)) {
      Log() << "\n";
      Console::warn(0, "Node flow sums to the number of nodes; was node flow provided, or are default node weights being used? Normalizing.");
    } else {
      Log() << "\n";
      Console::warn(0, "Node flow sums to {:g}, normalizing.", sumFlow);
    }
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlow[i] /= sumFlow;
    }
  }
}

struct IterationResult {
  double alpha;
  double beta;
  unsigned int iterations;
  double error;
  bool converged;
  double rate;
  unsigned int acceleratedIterations;
};

template <typename Iteration>
IterationResult powerIterate(const Config& config, std::vector<double>& flow, const double teleportationProbability, Iteration&& iter)
{
  double alpha = teleportationProbability;
  double beta = 1.0 - alpha;
  double err = 0.0;

  const auto result = iterateToStationaryFlow(config, flow, [&](unsigned int iterations) {
    const double oldErr = err;
    err = iter(iterations, alpha, beta);

    // Perturb the system if equilibrium, but keep alpha a probability
    if (std::abs(err - oldErr) < 1e-17) {
      alpha = std::min(alpha + 1.0e-12, 1.0);
      beta = 1.0 - alpha;
    }
    return err;
  });

  // The perturbation only steers the iteration. Return the configured rate, which
  // scales the recorded link flow.
  return { teleportationProbability, 1.0 - teleportationProbability, result.iterations, result.error, result.converged, result.rate, result.acceleratedIterations };
}

double FlowCalculator::accumulateDanglingRank() const noexcept
{
  // Two ways of locating the dangling nodes, one fast and one general. The directed
  // model orders them first, making their flow a prefix; bipartite input cannot use
  // that ordering, so their positions were collected explicitly. An empty list means
  // the prefix form applies -- including the case of no dangling nodes at all, where
  // both forms sum to zero.
  if (danglingIndices.empty()) {
    return std::accumulate(cbegin(nodeFlow), cbegin(nodeFlow) + nonDanglingStartIndex, 0.0);
  }

  double sum = 0.0;
  for (const auto i : danglingIndices) {
    sum += nodeFlow[i];
  }
  return sum;
}

template <typename Links>
void FlowCalculator::calcDirectedFlow(const StateNetwork& network, const Config& config, Links links) noexcept
{
  m_flowMethod = "directed links";
  m_teleportation = fmt::format(FMT_STRING("{}, to {}"), config.recordedTeleportation ? "recorded" : "unrecorded", config.teleportToNodes ? "nodes" : "links");

  // Calculate the teleport rate distribution
  if (config.teleportToNodes) {
    double sumNodeWeights = 0.0;

    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
      nodeTeleportWeights[nodeIndex] = node.weight;
      sumNodeWeights += node.weight;
    });

    normalize(nodeTeleportWeights, sumNodeWeights);
  } else {
    // Teleport to links

    // Teleport proportionally to out-degree, or in-degree if recorded teleportation.
    // Normalized by their own sum, so the weights sum to 1 to rounding. The power
    // iteration rescales the flow whenever its total drifts from 1, and weights that
    // sum to 1 - 1e-10 make it cycle there instead of converging.
    links.addValues(nodeTeleportWeights, config.recordedTeleportation);
    normalize(nodeTeleportWeights);
  }

  // Normalize link weights with respect to its source nodes total out-link weight;
  links.divideBySource(sumLinkOutWeight);
  auto addStep = links.stepper(numNodes);

  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  double danglingRank;

  // Calculate PageRank
  const auto iteration = [&](const auto iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();

    // Flow from teleportation
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowTmp[i] = teleportationFlow * nodeTeleportWeights[i];
    }

    // Flow from links
    addStep(nodeFlow, beta, nodeFlowTmp);

    // Update node flow from the power iteration above and check if converged
    double nodeFlowDiff = -1.0; // Start with -1.0 so we don't have to subtract it later
    double error = 0.0;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowDiff += nodeFlowTmp[i];
      error += std::abs(nodeFlowTmp[i] - nodeFlow[i]);
    }

    nodeFlow = nodeFlowTmp;

    // Normalize if needed
    if (std::abs(nodeFlowDiff) > 1.0e-10) {
      Console::detail(1, "normalizing flow after {} power iterations with error {:g}", iter, nodeFlowDiff);
      normalize(nodeFlow, nodeFlowDiff + 1.0);
    }

    return error;
  };

  const auto result = powerIterate(config, nodeFlow, config.teleportationProbability, iteration);
  recordPageRank(result.iterations, result.error, result.converged, result.rate, result.acceleratedIterations);

  double sumNodeRank = 1.0;
  double beta = result.beta;

  if (!config.recordedTeleportation) {
    // Take one last power iteration excluding the teleportation
    // and normalize node flow
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);

    links.addStepDividedBy(nodeFlowTmp, sumNodeRank, nodeFlow);

    beta = 1.0;
  }

  // Update the links with their global flow from the PageRank values.
  // Note: beta is set to 1 if unrecorded teleportation
  links.multiplyBySource(nodeFlowTmp, beta, sumNodeRank);
}

void FlowCalculator::calcDirectedImplicitFlow(StateNetwork& network, const Config& config)
{
  auto& links = *network.m_implicitLinks;

  // No link list needs the dangling nodes first here, so the nodes keep the network's order
  nodeIndices.resize(numNodes);
  std::iota(begin(nodeIndices), end(nodeIndices), 0);

  // The two values of each state node start as its scales, which give the weights of its
  // links, and end as its flow scales
  links.intraFlowScale = links.intraScale;
  links.relaxFlowScale = links.relaxScale;
  const FactoredLinks factoredLinks { links, links.intraFlowScale, links.relaxFlowScale };

  // The link-weight totals are summed from the links, per source node first, as for links
  // listed one by one. The flow starts from each node's share of the weighted degree,
  // with a self-link counted once.
  double sumSelfLinkWeight = 0.0;
  factoredLinks.addValues(nodeFlow, true);
  for (unsigned int s = 0; s < numNodes; ++s) {
    nodeOutDegree[s] = links.outDegree(s);
    if (nodeOutDegree[s] == 0) {
      danglingIndices.push_back(s);
    }
    sumLinkOutWeight[s] = links.outWeight(s);
    const double selfLinkWeight = links.selfLinkWeight(s);
    sumSelfLinkWeight += selfLinkWeight;
    nodeFlow[s] += sumLinkOutWeight[s] - selfLinkWeight;
  }
  sumLinkWeight = std::accumulate(cbegin(sumLinkOutWeight), cend(sumLinkOutWeight), 0.0);
  sumWeightedDegree = 2 * sumLinkWeight - sumSelfLinkWeight;
  normalize(nodeFlow, sumWeightedDegree);

  calcDirectedFlow(network, config, factoredLinks);

  // What each node sends and receives along its links, which finalize() has no list of
  implicitLinkExitFlow.assign(numNodes, 0.0);
  implicitLinkEnterFlow.assign(numNodes, 0.0);
  for (unsigned int s = 0; s < numNodes; ++s) {
    implicitLinkExitFlow[s] = links.outFlow(s);
  }
  factoredLinks.addValues(implicitLinkEnterFlow, true);
}

void FlowCalculator::calcDirectedRelaxToSelfFlow(const StateNetwork& network, const Config& config) noexcept
{
  // Node flow for --multilayer-relax-to-self. This mirrors calcDirectedFlow but
  // uses a two-step transition: an intra-layer link is an ordinary one-hop, while
  // an inter-layer link (to the same physical node in another layer) is transient
  // -- its flow is relayed through the target's intra-layer out-links (the deferred
  // relax intra-step) within the same iteration, so the inter-layer target accrues
  // no visit. The fused inter+intra step equals the default spread model's
  // transition, so the stationary node flow is exactly spread's on the compact
  // O(L*k) network -- the same two-step trick as calcDirectedBipartiteFlow. The
  // matching link flow is produced in finalize().
  m_flowMethod = "directed multilayer relax-to-self (two-step)";
  m_teleportation = fmt::format(FMT_STRING("{}, to {}"), config.recordedTeleportation ? "recorded" : "unrecorded", config.teleportToNodes ? "nodes" : "links");

  // Classify links: an inter-layer link connects two states of the same physical node.
  std::vector<unsigned int> physId(numNodes, 0);
  forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) { physId[nodeIndex] = node.physicalId; });
  std::vector<char> isInterLayer(flowLinks.size(), 0);
  for (unsigned int k = 0; k < flowLinks.size(); ++k) {
    const auto& link = flowLinks[k];
    isInterLayer[k] = physId[link.source] == physId[link.target] && link.source != link.target;
  }

  // Calculate the teleport rate distribution
  if (config.teleportToNodes) {
    double sumNodeWeights = 0.0;

    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
      nodeTeleportWeights[nodeIndex] = node.weight;
      sumNodeWeights += node.weight;
    });

    normalize(nodeTeleportWeights, sumNodeWeights);
  } else if (!config.recordedTeleportation) {
    // Teleport proportionally to out-degree. A node has the same out-weight here as
    // in the spread network.
    for (const auto& link : flowLinks) {
      nodeTeleportWeights[link.source] += link.flow;
    }
    normalize(nodeTeleportWeights);
  } else {
    // Teleport proportionally to in-degree in the spread network, where the weight of
    // an inter-layer link lands on the target's intra-layer out-neighbours instead of
    // on the target itself (#1313).
    std::vector<double> intraOutWeight(numNodes, 0.0);
    std::vector<double> interInWeight(numNodes, 0.0);
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (isInterLayer[k]) {
        interInWeight[link.target] += link.flow;
      } else {
        intraOutWeight[link.source] += link.flow;
        nodeTeleportWeights[link.target] += link.flow;
      }
    }
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (!isInterLayer[k] && intraOutWeight[link.source] > 0.0) {
        nodeTeleportWeights[link.target] += interInWeight[link.source] * link.flow / intraOutWeight[link.source];
      }
    }
    normalize(nodeTeleportWeights);
  }

  // Normalize link weights with respect to its source nodes total out-link weight;
  for (auto& link : flowLinks) {
    if (sumLinkOutWeight[link.source] > 0) {
      link.flow /= sumLinkOutWeight[link.source];
    }
  }

  // Accumulate per-node intra-layer out-mass.
  std::vector<double> intraOutSum(numNodes, 0.0);
  for (unsigned int k = 0; k < flowLinks.size(); ++k) {
    if (!isInterLayer[k]) {
      intraOutSum[flowLinks[k].source] += flowLinks[k].flow;
    }
  }

  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  std::vector<double> interArrived(numNodes, 0.0);
  double danglingRank;

  // One fused transition step. First pass: every intra-layer link makes the ordinary
  // one-hop dst += beta * P(src->dst) * src[src], while flow arriving on an inter-layer
  // link is held back in interArrived (its target is not visited). Second pass: push
  // that held-back flow on through the target's intra-layer out-links, split by their
  // transition probability -- the deferred relax intra-step.
  const auto twoStep = [&](const double beta, const std::vector<double>& src, std::vector<double>& dst) {
    std::fill(interArrived.begin(), interArrived.end(), 0.0);
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (isInterLayer[k]) {
        interArrived[link.target] += beta * link.flow * src[link.source];
      } else {
        dst[link.target] += beta * link.flow * src[link.source];
      }
    }
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      if (!isInterLayer[k] && intraOutSum[link.source] > 0.0) {
        dst[link.target] += interArrived[link.source] * link.flow / intraOutSum[link.source];
      }
    }
  };

  const auto iteration = [&](const auto iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowTmp[i] = teleportationFlow * nodeTeleportWeights[i];
    }
    twoStep(beta, nodeFlow, nodeFlowTmp);

    double nodeFlowDiff = -1.0;
    double error = 0.0;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowDiff += nodeFlowTmp[i];
      error += std::abs(nodeFlowTmp[i] - nodeFlow[i]);
    }
    nodeFlow = nodeFlowTmp;
    if (std::abs(nodeFlowDiff) > 1.0e-10) {
      Console::detail(1, "normalizing flow after {} power iterations with error {:g}", iter, nodeFlowDiff);
      normalize(nodeFlow, nodeFlowDiff + 1.0);
    }
    return error;
  };

  const auto result = powerIterate(config, nodeFlow, config.teleportationProbability, iteration);
  recordPageRank(result.iterations, result.error, result.converged, result.rate, result.acceleratedIterations);

  double sumNodeRank = 1.0;
  double beta = result.beta;

  if (!config.recordedTeleportation) {
    // Take one last (un-teleported) two-step iteration and normalize node flow.
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);
    twoStep(1.0, nodeFlowTmp, nodeFlow);
    if (sumNodeRank > 0.0) {
      normalize(nodeFlow, sumNodeRank);
    }
    beta = 1.0;
  }

  // Update the links with their global flow from the PageRank values.
  // (Inter-layer links get their transit flow here; finalize() also relays it onto
  // the target's intra-layer links for the matching two-step link flow.)
  for (auto& link : flowLinks) {
    link.flow *= beta * nodeFlowTmp[link.source] / sumNodeRank;
  }
}

void FlowCalculator::calcDirectedRegularizedFlow(const StateNetwork& network, const Config& config) noexcept
{
  m_flowMethod = "directed regularized flow";
  m_teleportation = "recorded, Bayesian prior to nodes";

  // Calculate node weights w_i = s_i/k_i, where s_i is the node strength (weighted degree) and k_i the (unweighted) degree
  unsigned int N = network.numNodes();

  std::vector<unsigned int> k_out(N, 0);
  std::vector<unsigned int> k_in(N, 0);
  std::vector<double> s_out(N, 0);
  std::vector<double> s_in(N, 0);
  // Average link weight sum(s_in + s_out) / sum(k_in + k_out) (Eq. 13 in Smiljanić et al. 2021).
  // Every link is one out-link and one in-link, a self-link too, as in u_out and u_in below,
  // so this is sumLinkWeight / numLinks, not the undirected sumWeightedDegree / sumDegree (#1204).
  double sum_s = sumLinkWeight;
  unsigned int sum_k = network.numLinks();
  if (sum_k == 0) {
    const auto uniformFlow = 1.0 / N;
    std::fill(nodeFlow.begin(), nodeFlow.end(), uniformFlow);
    std::fill(nodeTeleportWeights.begin(), nodeTeleportWeights.end(), uniformFlow);
    nodeTeleportFlow.assign(numNodes, uniformFlow);
    return;
  }
  double average_weight = sum_s / sum_k;

  for (auto& link : flowLinks) {
    k_out[link.source] += 1;
    s_out[link.source] += link.flow;
    k_in[link.target] += 1;
    s_in[link.target] += link.flow;
  }

  double min_u_out = std::numeric_limits<double>::max();
  double min_u_in = std::numeric_limits<double>::max();
  for (unsigned int i = 0; i < N; ++i) {
    if (k_out[i] > 0) {
      min_u_out = std::min(min_u_out, s_out[i] / k_out[i]);
    }
    if (k_in[i] > 0) {
      min_u_in = std::min(min_u_in, s_in[i] / k_in[i]);
    }
  }

  auto u_out = [&s_out, &k_out, min_u_out](auto i) { return k_out[i] == 0 ? min_u_out : s_out[i] / k_out[i]; };
  auto u_in = [&s_in, &k_in, min_u_in](auto i) { return k_in[i] == 0 ? min_u_in : s_in[i] / k_in[i]; };

  unsigned int numNodesAsTeleportationTargets = config.noSelfLinks ? N - 1 : N;
  double lambda = config.regularizationStrength * std::log(N) / numNodesAsTeleportationTargets;
  if (network.numPhysicalNodes() < N) {
    // Adjust for higher-order network, lnN/N^2 recovers lnN/N on physical network, but divide by N again because physically unconstrained teleportation
    unsigned int Np = network.numPhysicalNodes();
    lambda = config.regularizationStrength * std::log(Np) / (static_cast<double>(Np) * Np * Np);
  }
  double u_t = average_weight;

  double sum_u_in = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    sum_u_in += u_in(i);
  }

  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportWeights[i] = u_in(i) / sum_u_in;
  }

  std::function<double(unsigned int)> t_out_withoutSelfLinks = [lambda, u_t, u_out, u_in, sum_u_in](unsigned int i) { return lambda / u_t * u_out(i) * (sum_u_in - u_in(i)); };
  std::function<double(unsigned int)> t_out_withSelfLinks = [lambda, u_t, u_out, sum_u_in](unsigned int i) { return lambda / u_t * u_out(i) * sum_u_in; };
  auto t_out = config.noSelfLinks ? t_out_withoutSelfLinks : t_out_withSelfLinks;

  std::vector<double> alpha(N, 0);
  for (unsigned int i = 0; i < N; ++i) {
    auto t_i = t_out(i);
    // = 1 for dangling nodes, also at strength 0 where t_i = 0 would make it 0/0 (#1144)
    alpha[i] = s_out[i] > 0 ? t_i / (s_out[i] + t_i) : 1.0;
    if (config.noSelfLinks) {
      // Inflate to adjust for no self-teleportation. Teleporting at alpha / (1 - w_i) to every
      // node, the node itself included, sends alpha w_j / (1 - w_i) to each other node j: what
      // teleporting at alpha to the others only sends. The self part is no step of the walk:
      // the node follows its links at 1 - alpha (the beta below), and since a node always
      // shares its module with itself, the map equation never charges it. This keeps each
      // teleportation flow a source term times a target weight, which the map equation sums
      // over modules.
      alpha[i] /= 1 - nodeTeleportWeights[i];
    }
  }

  // Normalize link weights with respect to its source nodes total out-link weight;
  for (auto& link : flowLinks) {
    if (sumLinkOutWeight[link.source] > 0) {
      link.flow /= sumLinkOutWeight[link.source];
    }
  }

  const StepsByTarget steps(flowLinks, numNodes);
  std::vector<double> linkRate(numNodes);
  for (unsigned int i = 0; i < numNodes; ++i) {
    linkRate[i] = 1 - alpha[i] * (config.noSelfLinks ? 1 - nodeTeleportWeights[i] : 1);
  }

  std::vector<double> nodeFlowTmp(numNodes, 0.0);

  // Calculate PageRank
  const auto iteration = [&](const auto iter) {
    double teleTmp = 0.0;
    for (unsigned int i = 0; i < N; ++i) {
      teleTmp += alpha[i] * nodeFlow[i];
    }

    for (unsigned int i = 0; i < N; ++i) {
      nodeFlowTmp[i] = nodeTeleportWeights[i] * (config.noSelfLinks ? (teleTmp - alpha[i] * nodeFlow[i]) : teleTmp);
    }

    // Flow from links
    steps.addStep(nodeFlowTmp, [&](double& sum, unsigned int source, double probability) {
      const double flow = linkRate[source] * probability * nodeFlow[source];
      sum += flow;
    });

    // Update node flow from the power iteration above and check if converged
    double nodeFlowDiff = -1.0; // Start with -1.0 so we don't have to subtract it later
    double error = 0.0;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowDiff += nodeFlowTmp[i];
      error += std::abs(nodeFlowTmp[i] - nodeFlow[i]);
    }

    nodeFlow = nodeFlowTmp;

    // Normalize if needed
    if (std::abs(nodeFlowDiff) > 1.0e-10) {
      Console::detail(1, "normalizing ranks after {} power iterations with error {:g}", iter, nodeFlowDiff);
      normalize(nodeFlow, nodeFlowDiff + 1.0);
    }

    return error;
  };

  const auto result = iterateToStationaryFlow(config, nodeFlow, iteration);
  recordPageRank(result.iterations, result.error, result.converged, result.rate, result.acceleratedIterations);

  double sumNodeRank = 1.0;
  for (auto& link : flowLinks) {
    double beta = 1 - alpha[link.source] * (config.noSelfLinks ? 1 - nodeTeleportWeights[link.source] : 1);
    link.flow *= beta * nodeFlow[link.source] / sumNodeRank;
  }

  nodeTeleportFlow.assign(numNodes, 0.0);
  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportFlow[i] = nodeFlow[i] * alpha[i];
  }
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
void FlowCalculator::calcDirectedRegularizedMultilayerFlow(const StateNetwork& network, const Config& config)
{
  // Calculate node weights w_i = s_i/k_i, where s_i is the node strength (weighted degree) and k_i the (unweighted) degree
  unsigned int N = network.numNodes();
  unsigned int N_phys = network.numPhysicalNodes();
  unsigned int L = network.numLayers();
  // unsigned int N_states = network.numNodes();
  // double nodeWeight = 1.0 / N;
  // double interOutWeight = config.regularizationStrength * std::log(L);

  // Log(1) << "\n N: " << N_phys << ", N_states: " << N << ", L: " << L << "\n";
  // Log(1) << "ln(N)/(NL): " << std::log(N_phys) / (N_phys * L) << "\n";
  // Log(1) << "ln(N)/(L): " << std::log(N_phys) / (L) << "\n";

  std::vector<unsigned int> layerIds(N, 0);
  std::vector<unsigned int> physicalIds(N, 0);

  std::unordered_map<unsigned int, unsigned int> layerIdToIndex;
  unsigned int layerIndex = 0;
  for (unsigned int layerId : network.layers()) {
    layerIdToIndex[layerId] = layerIndex++;
    // Log(1) << "Layer " << layerId << " -> index " << layerIdToIndex[layerId] << "\n";
  }
  // Log(1) << "\n -> " << layerIdToIndex.size() << " layers...\n";

  std::vector<bool> isInterLink(flowLinks.size(), false);
  std::vector<unsigned int> layerIndices(N);

  // The prior a state node carries depends on the shape of the state network around it:
  // how many nodes its own layer holds (its prior targets) and how many layers hold its
  // physical node. Both are read off the network rather than assumed, so this covers a
  // state network built with --multilayer-skip-absent-nodes as well as the default full
  // one, where they are N_phys and L for every node.
  std::vector<unsigned int> numNodesInLayer(L, 0);
  std::unordered_map<unsigned int, unsigned int> numLayersOfPhysNode;

  forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
    layerIds[nodeIndex] = node.layerId;
    physicalIds[nodeIndex] = node.physicalId;
    layerIndices[nodeIndex] = layerIdToIndex[node.layerId];
    ++numNodesInLayer[layerIndices[nodeIndex]];
    ++numLayersOfPhysNode[node.physicalId];
  });

  unsigned int linkIndex = 0;

  // Log(1) << "\nLinks:\n";

  for (const auto& link : flowLinks) {
    isInterLink[linkIndex] = physicalIds[link.source] == physicalIds[link.target];
    // Log(1) << linkIndex << ": (" << layerIds[link.source] << "," << physicalIds[link.source] << ") -> (" << layerIds[link.target] << "," << physicalIds[link.target] << ") is inter: " << isInterLink[linkIndex] << "\n";
    ++linkIndex;
  }

  std::vector<unsigned int> k_out(N, 0);
  std::vector<unsigned int> k_in(N, 0);
  std::vector<double> s_out(N, 0);
  std::vector<double> s_in(N, 0);
  std::vector<double> inter_out(N, 0);
  // double sum_s = sumWeightedDegree;
  // unsigned int sum_k = network.sumDegree();
  // double average_weight = sum_s / sum_k;

  linkIndex = 0;
  for (auto& link : flowLinks) {
    if (isInterLink[linkIndex++]) {
      inter_out[link.source] += link.flow;
    } else {
      k_out[link.source] += 1;
      s_out[link.source] += link.flow;
      k_in[link.target] += 1;
      s_in[link.target] += link.flow;
      // if (link.source == 0) {
      //   Log(1) << link.source << " -> " << link.target << " => k_out[0] -> " << k_out[link.source] << "\n";
      // }
    }
  }

  // auto gamma = [s_out, intraOutWeight, interOutWeight](auto i) { return 1 + interOutWeight / (s_out[i] + intraOutWeight); };

  // double min_u_out = std::numeric_limits<double>::max();
  // double min_u_in = std::numeric_limits<double>::max();
  // for (unsigned int i = 0; i < N; ++i) {
  //   if (k_out[i] > 0) {
  //     min_u_out = std::min(min_u_out, s_out[i] / k_out[i]);
  //   }
  //   if (k_in[i] > 0) {
  //     min_u_in = std::min(min_u_in, s_in[i] / k_in[i]);
  //   }
  // }

  // auto u_out = [s_out, k_out, min_u_out](auto i) { return k_out[i] == 0 ? min_u_out : s_out[i] / k_out[i]; };
  // auto u_in = [s_in, k_in, min_u_in](auto i) { return k_in[i] == 0 ? min_u_in : s_in[i] / k_in[i]; };

  // unsigned int numNodesAsTeleportationTargets = config.noSelfLinks ? N - 1 : N;
  // double lambda = config.regularizationStrength * std::log(N) / numNodesAsTeleportationTargets;
  // double u_t = average_weight;

  // double sum_u_in = 0.0;
  // for (unsigned int i = 0; i < N; ++i) {
  //   sum_u_in += u_in(i);
  // }

  // The intra-layer prior uses the continuous configuration model of the single-layer
  // regularized flow: the prior weight from state node i to state node j in the same
  // layer is c_ij = (sum_kappa / sum_sigma) * u_out(i) * u_in(j), where u is a node's
  // mean link weight per distinct neighbour. Every quantity is measured inside the
  // layer, over the nodes that layer holds, so a layer's own weight scale sets its prior.
  std::vector<double> u_out(N, 0.0);
  std::vector<double> u_in(N, 0.0);
  std::vector<double> minUOut(L, std::numeric_limits<double>::max());
  std::vector<double> minUIn(L, std::numeric_limits<double>::max());

  for (unsigned int i = 0; i < N; ++i) {
    const auto layer = layerIndices[i];
    if (k_out[i] > 0) {
      minUOut[layer] = std::min(minUOut[layer], s_out[i] / k_out[i]);
    }
    if (k_in[i] > 0) {
      minUIn[layer] = std::min(minUIn[layer], s_in[i] / k_in[i]);
    }
  }

  for (unsigned int a = 0; a < L; ++a) {
    // A layer with no intra links has no weight scale of its own to borrow from.
    if (minUOut[a] == std::numeric_limits<double>::max()) {
      minUOut[a] = 1.0;
    }
    if (minUIn[a] == std::numeric_limits<double>::max()) {
      minUIn[a] = 1.0;
    }
  }

  std::vector<double> sumUIn(L, 0.0);
  std::vector<double> sumDegree(L, 0.0);
  std::vector<double> sumStrength(L, 0.0);
  std::vector<double> sumSOut(L, 0.0);

  for (unsigned int i = 0; i < N; ++i) {
    const auto layer = layerIndices[i];
    u_out[i] = k_out[i] == 0 ? minUOut[layer] : s_out[i] / k_out[i];
    u_in[i] = k_in[i] == 0 ? minUIn[layer] : s_in[i] / k_in[i];
    sumUIn[layer] += u_in[i];
    sumDegree[layer] += k_in[i] + k_out[i];
    sumStrength[layer] += s_in[i] + s_out[i];
    sumSOut[layer] += s_out[i];
  }

  // A zero intra-layer prior is not a weak prior: there is nothing to regularize inside a
  // layer, so the intra-layer step falls back to the unregularized flow model. There,
  // teleportation is left to nodes with no out-link to follow, it goes to links rather
  // than uniformly over nodes, and it is not recorded in the codelength.
  const bool intraPriorIsZero = config.regularizationStrength * config.intraRegularizationStrength == 0.0;

  // What a state node spreads over its layer is lambda_intra times the sum of the c_ij
  // above, with lambda_intra = ln(N)/(L_i N): the per-target rate that keeps the
  // connectivity the prior induces between physical nodes at the ln(N)/N threshold. A
  // node in fewer layers gets a higher rate per layer, because the pair has fewer layers
  // in which to meet.
  //
  // --intra-regularization-strength 0 drops this term, so a state node with observed
  // out-links follows them alone. One without any still has to pass on the flow that
  // reaches it from its own counterparts in other layers, so alpha stays 1 there.
  std::vector<double> intraOutWeight(N, 0.0);
  std::vector<bool> avoidSelfTeleportation(N, false);

  for (unsigned int i = 0; i < N; ++i) {
    const auto layer = layerIndices[i];
    const auto numLayersForNode = numLayersOfPhysNode[physicalIds[i]];
    const double lambdaIntra = config.regularizationStrength * config.intraRegularizationStrength * std::log(N_phys) / (static_cast<double>(numLayersForNode) * N_phys);
    // sum_kappa / sum_sigma is the inverse mean link weight of the layer.
    const double invMeanWeight = sumStrength[layer] > 0 ? sumDegree[layer] / sumStrength[layer] : 1.0;
    const double sumTargets = config.noSelfLinks ? sumUIn[layer] - u_in[i] : sumUIn[layer];

    intraOutWeight[i] = lambdaIntra * invMeanWeight * u_out[i] * sumTargets;
    if (intraPriorIsZero) {
      nodeTeleportWeights[i] = sumSOut[layer] > 0 ? s_out[i] / sumSOut[layer] : 1.0 / numNodesInLayer[layer];
    } else {
      nodeTeleportWeights[i] = sumUIn[layer] > 0 ? u_in[i] / sumUIn[layer] : 1.0 / numNodesInLayer[layer];
    }
    // A node that is its layer's only teleport target has nowhere else to go, so the
    // correction for forbidden self-teleportation cannot apply to it: it would divide by
    // zero here and then cancel the layer's whole teleport flow.
    avoidSelfTeleportation[i] = config.noSelfLinks && nodeTeleportWeights[i] < 1.0;
  }

  // std::function<double(unsigned int)> t_out_withoutSelfLinks = [lambda, u_t, u_out, u_in, sum_u_in](unsigned int i) { return lambda / u_t * u_out(i) * (sum_u_in - u_in(i)); };
  // std::function<double(unsigned int)> t_out_withSelfLinks = [lambda, u_t, u_out, sum_u_in](unsigned int i) { return lambda / u_t * u_out(i) * sum_u_in; };
  // auto t_out = config.noSelfLinks ? t_out_withoutSelfLinks : t_out_withSelfLinks;

  auto intraLayerTeleRate = [&s_out, &k_out, &intraOutWeight](auto i) { return k_out[i] == 0 ? 1 : intraOutWeight[i] / (intraOutWeight[i] + s_out[i]); };

  std::vector<double> alpha(N, 0);
  std::vector<double> alphaInter(N, 0);
  // Log(1) << "\nTele probabilities:\n";
  for (unsigned int i = 0; i < N; ++i) {
    // auto t_i = t_out(i);
    alpha[i] = intraLayerTeleRate(i); // = 1 for dangling nodes
    double intraOutTotal = s_out[i] + intraOutWeight[i];
    if (intraPriorIsZero && k_out[i] == 0) {
      // Nothing observed here and no prior to stand in for it, so the unrecorded
      // teleportation takes the place of the missing out-links and has to carry their
      // weight against the inter-layer step: the flow a typical node of the layer sends
      // out. Without this the vertical step would take all of the node's flow simply
      // because nothing was observed at it, which is the sparsity artifact the
      // regularization exists to remove, and the relax-rate model does not have it
      // either -- there the split between layers is set by r, not by what was observed.
      intraOutTotal = numNodesInLayer[layerIndices[i]] > 0
          ? sumSOut[layerIndices[i]] / numNodesInLayer[layerIndices[i]]
          : 0.0;
    }
    const double sumOutWeight = inter_out[i] + intraOutTotal;
    // A node with no prior, no observed links and no inter-layer coupling has nothing to
    // divide by. It takes a prior turned off through --regularization-strength 0 or both
    // of its two parts, leaving an isolated node with no flow to distribute.
    alphaInter[i] = sumOutWeight == 0 ? 0 : inter_out[i] / sumOutWeight;
    if (avoidSelfTeleportation[i]) {
      // Inflate to adjust for no self-teleportation, as in calcDirectedRegularizedFlow.
      // The node then follows its links at intraLinkRate below, not at 1 - alpha.
      alpha[i] /= 1 - nodeTeleportWeights[i];
      // alphaInter[i] /= 1 - nodeTeleportWeights[i];
    }
    // Log(1) << i << ": intra: " << alpha[i] << ", inter: " << alphaInter[i] << "\n";
    // Log(1) << i << ": intra: " << alpha[i] << ", inter: " << alphaInter[i] << " (inter_out: " << inter_out[i] << ", s_out: " << s_out[i] << ", intra_prior_out: " << intraOutWeight[i] << ")\n";
  }

  // The share of the intra-step flow that follows the intra-layer links: 1 - alpha before the
  // inflation above. The power iteration and the link flows written after it both use it.
  auto intraLinkRate = [this, &alpha, &avoidSelfTeleportation](unsigned int i) {
    return 1 - alpha[i] * (avoidSelfTeleportation[i] ? 1 - nodeTeleportWeights[i] : 1);
  };

  // Log(1) << "\nLink probabilities:\n";
  // Normalize link weights to probabilities, separate for intra and inter links
  linkIndex = 0;
  for (auto& link : flowLinks) {
    // if (sumLinkOutWeight[link.source] > 0) {
    //   link.flow /= sumLinkOutWeight[link.source];
    // }
    if (isInterLink[linkIndex++]) {
      link.flow /= inter_out[link.source];
    } else {
      if (k_out[link.source] > 0) {
        link.flow /= s_out[link.source];
      }
    }
    // Log(1) << link.source << " -> " << link.target << ": " << link.flow << "\n";
  }

  std::vector<double> unrecordedInterFlow(N, 0);
  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  std::vector<double> layerTeleFlow(L, 0.0);

  for (unsigned int i = 0; i < N; ++i) {
    nodeFlow[i] = 1.0 / N;
  }

  // Calculate two-step PageRank:
  const auto iteration = [&](const auto iter) {
    // Log(1) << "\nIter " << iter << ":\n";

    // 1. Unrecorded inter-layer step: push fraction of flow on inter-layer links to temporary location
    linkIndex = 0;
    unrecordedInterFlow.assign(N, 0.0);
    for (auto& link : flowLinks) {
      if (!isInterLink[linkIndex++]) {
        continue;
      }
      unrecordedInterFlow[link.target] += alphaInter[link.source] * nodeFlow[link.source] * link.flow;
      // unrecordedInterFlow[link.target] += alphaInter[link.source] * nodeFlow[link.source] * link.flow * (config.noSelfLinks ? 1 - nodeTeleportWeights[link.source] : 1);
      // Log(1) << "  " << link.source << " -> " << link.target << ": unrecorded[" << link.target << "] += " << nodeFlow[link.source] << " * " << alphaInter[link.source] << " * " << link.flow << "\n";
    }

    // double sumFlow = 0.0;
    // double sumUnrecordedFlow = 0.0;
    // for (unsigned int i = 0; i < N; ++i) {
    //   sumFlow += nodeFlow[i];
    //   sumUnrecordedFlow += unrecordedInterFlow[i];
    // }
    // Log(1) << "  Sum flow: " << sumFlow << "\n";
    // Log(1) << "  Sum unrecorded flow: " << sumUnrecordedFlow << "\n";

    // 2. Recorded intra-layer step: push rest of flow plus temporarily stored flow to intra-layer with intra-layer teleportation
    layerTeleFlow.assign(L, 0.0);
    for (unsigned int i = 0; i < N; ++i) {
      layerTeleFlow[layerIndices[i]] += alpha[i] * ((1 - alphaInter[i]) * nodeFlow[i] + unrecordedInterFlow[i]);
      // Log(1) << "Node " << i << " in layer " << layerIndices[i] << ": alpha: " << alpha[i] << ", non-inter flow: " << (1 - alphaInter[i]) * nodeFlow[i] << ", unrecorded flow: " << unrecordedInterFlow[i] << ", += " << alpha[i] * ((1 - alphaInter[i]) * nodeFlow[i] + unrecordedInterFlow[i]) << " -> " << layerTeleFlow[layerIndices[i]] << "\n";
    }

    // for (unsigned int i = 0; i < layerTeleFlow.size(); ++i) {
    //   Log(1) << "Layer " << i << " tele flow: " << layerTeleFlow[i] << "\n";
    // }

    for (unsigned int i = 0; i < N; ++i) {
      // Without self-teleportation a node receives the teleportation of the other nodes in its
      // layer: the layer's total less its own, which it sends from its intra-step flow.
      const double selfTeleFlow = avoidSelfTeleportation[i] ? alpha[i] * ((1 - alphaInter[i]) * nodeFlow[i] + unrecordedInterFlow[i]) : 0;
      nodeFlowTmp[i] = nodeTeleportWeights[i] * (layerTeleFlow[layerIndices[i]] - selfTeleFlow);
      // nodeFlowTmp[i] = nodeTeleportWeights[i] * layerTeleFlow[layerIndices[i]];
      // Log(1) << i << ": tele flow: " << nodeFlowTmp[i] << "\n";
    }

    // Flow from links
    linkIndex = 0;
    for (const auto& link : flowLinks) {
      if (isInterLink[linkIndex++]) {
        continue;
      }
      nodeFlowTmp[link.target] += intraLinkRate(link.source) * link.flow * ((1 - alphaInter[link.source]) * nodeFlow[link.source] + unrecordedInterFlow[link.source]);
    }

    // Update node flow from the power iteration above and check if converged
    double nodeFlowDiff = -1.0; // Start with -1.0 so we don't have to subtract it later
    double error = 0.0;
    for (unsigned int i = 0; i < numNodes; ++i) {
      nodeFlowDiff += nodeFlowTmp[i];
      error += std::abs(nodeFlowTmp[i] - nodeFlow[i]);
    }

    nodeFlow = nodeFlowTmp;

    // Normalize if needed
    if (std::abs(nodeFlowDiff) > 1.0e-10) {
      Console::detail(1, "normalizing ranks after {} power iterations with error {:g}", iter, nodeFlowDiff);
      if (std::abs(nodeFlowDiff) > 1.0e-4) {
        throw std::runtime_error(fmt::format(FMT_STRING("Total flow differs from 1 by {} after {} iterations. Please report the issue.\n"), nodeFlowDiff, iter));
      }
      normalize(nodeFlow, nodeFlowDiff + 1.0);
    }

    return error;
  };

  // Recorded here too, so the exported outcome means the same thing for every flow
  // model: this loop warned but reported nothing, leaving the run report without a flow
  // object at all for regularized multilayer input.
  const auto result = iterateToStationaryFlow(config, nodeFlow, iteration);
  recordPageRank(result.iterations, result.error, result.converged, result.rate, result.acceleratedIterations);

  for (unsigned int i = 0; i < layerTeleFlow.size(); ++i) {
    sumTeleFlow += layerTeleFlow[i];
  }

  // What each state node passes on to the intra-layer step, once the unrecorded
  // inter-layer step has moved flow between its own counterparts in other layers.
  std::vector<double> intraStepFlow(N, 0.0);
  for (unsigned int i = 0; i < N; ++i) {
    intraStepFlow[i] = (1 - alphaInter[i]) * nodeFlow[i] + unrecordedInterFlow[i];
  }

  // Without an intra-layer prior, teleportation only passes on the flow of state nodes
  // that have no observed out-link in their layer, and it stays out of the codelength.
  // As in the unregularized flow model, take one last step without it and renormalize to
  // the flow that moves along observed links. With no such node this changes nothing:
  // every alpha is then zero, so no flow teleports and the normalization is one.
  double movingFlow = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    if (k_out[i] > 0) {
      movingFlow += intraStepFlow[i];
    }
  }
  const bool unrecordedIntraTeleportation = intraPriorIsZero && movingFlow > 0;
  const double intraStepNorm = unrecordedIntraTeleportation ? movingFlow : 1.0;

  linkIndex = 0;
  enterFlow.assign(numNodes, 0.0);
  exitFlow.assign(numNodes, 0.0);
  for (auto& link : flowLinks) {
    if (isInterLink[linkIndex++]) {
      link.flow = alphaInter[link.source] * nodeFlow[link.source] * link.flow;
      // Need to add enter/exit flow to eventually collapse
      exitFlow[link.source] += link.flow;
      enterFlow[link.target] += link.flow;
    } else {
      link.flow = intraLinkRate(link.source) * link.flow * intraStepFlow[link.source] / intraStepNorm;
      exitFlow[link.source] += link.flow;
      enterFlow[link.target] += link.flow;
    }
  }

  nodeTeleportFlow.assign(numNodes, 0.0);

  if (unrecordedIntraTeleportation) {
    // A visit is an intra-layer link step, so that is all the reported flow counts. The
    // inter-layer step is unrecorded by construction and teleportation is now too, which
    // leaves every teleport flow zero and nothing for the codelength to charge for.
    sumTeleFlow = 0.0;
    nodeFlow.assign(numNodes, 0.0);
    linkIndex = 0;
    for (const auto& link : flowLinks) {
      if (isInterLink[linkIndex++]) {
        continue;
      }
      nodeFlow[link.target] += link.flow;
    }
    return;
  }

  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportFlow[i] = alpha[i] * intraStepFlow[i];

    exitFlow[i] += nodeTeleportFlow[i] * (1 - nodeTeleportWeights[i]); // + node.intraLayerTeleFlow * (1 - node.intraLayerTeleWeight);
    enterFlow[i] += (layerTeleFlow[layerIndices[i]] - nodeTeleportFlow[i]) * nodeTeleportWeights[i];
  }
}
#endif // INFOMAP_FEATURE_REGULARIZED_MULTILAYER

void FlowCalculator::calcUndirectedRegularizedFlow(const StateNetwork& network, const Config& config) noexcept
{
  m_flowMethod = "undirected regularized flow";
  m_teleportation = "recorded, Bayesian prior to nodes";

  // Calculate node weights w_i = s_i/k_i, where s_i is the node strength (weighted degree) and k_i the (unweighted) degree
  unsigned int N = network.numNodes();
  std::vector<unsigned int> k(N, 0);
  std::vector<double> s(N, 0);
  double sum_s = sumWeightedDegree;
  // An undirected run reads a link a b and its opposite link b a as one link (#1203, #1366)
  unsigned int sum_k = network.sumDegree();
  if (sum_k == 0) {
    const auto uniformFlow = 1.0 / N;
    std::fill(nodeFlow.begin(), nodeFlow.end(), uniformFlow);
    std::fill(nodeTeleportWeights.begin(), nodeTeleportWeights.end(), uniformFlow);
    nodeTeleportFlow.assign(numNodes, uniformFlow);
    return;
  }
  double average_weight = sum_s / sum_k;

  // Undirected flow keeps the network's node order, so these are its CSR indices
  for (auto& link : flowLinks) {
    k[link.source] += 1;
    s[link.source] += link.flow;
    if (link.source != link.target) {
      k[link.target] += 1;
      s[link.target] += link.flow;
    }
  }

  double min_u = std::numeric_limits<double>::max();
  for (unsigned int i = 0; i < N; ++i) {
    if (k[i] > 0) {
      min_u = std::min(min_u, s[i] / k[i]);
    }
  }

  auto u = [&s, &k, min_u](auto i) { return k[i] == 0 ? min_u : s[i] / k[i]; };

  unsigned int numNodesAsTeleportationTargets = config.noSelfLinks ? N - 1 : N;
  double lambda = config.regularizationStrength * std::log(N) / numNodesAsTeleportationTargets;
  if (network.numPhysicalNodes() < N) {
    // Adjust for higher-order network, lnN/N^2 recovers lnN/N on physical network, but divide by N again because physically unconstrained teleportation
    unsigned int Np = network.numPhysicalNodes();
    lambda = config.regularizationStrength * std::log(Np) / (static_cast<double>(Np) * Np * Np);
  }
  double u_t = average_weight;

  double sum_u = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    sum_u += u(i);
  }

  // nodeTeleportWeights is the fraction of teleportation flow landing on each node. This is proportional to u_in
  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportWeights[i] = u(i) / sum_u;
  }

  std::function<double(unsigned int)> t_withoutSelfLinks = [lambda, u_t, u, sum_u](unsigned int i) { return lambda / u_t * u(i) * (sum_u - u(i)); };
  std::function<double(unsigned int)> t_withSelfLinks = [lambda, u_t, u, sum_u](unsigned int i) { return lambda / u_t * u(i) * sum_u; };
  auto t = config.noSelfLinks ? t_withoutSelfLinks : t_withSelfLinks;

  std::vector<double> alpha(N, 0);
  double sum_t = 0.0;
  for (unsigned int i = 0; i < N; ++i) {
    auto t_i = t(i);
    // = 1 for isolated nodes, also at strength 0 where t_i = 0 would make it 0/0 (#1144)
    alpha[i] = s[i] > 0 ? t_i / (s[i] + t_i) : 1.0;
    if (config.noSelfLinks) {
      // Inflate to adjust for no self-teleportation, as in calcDirectedRegularizedFlow
      alpha[i] /= 1 - nodeTeleportWeights[i];
    }
    sum_t += t_i;
  }

  for (auto& link : flowLinks) {
    if (sumLinkOutWeight[link.source] > 0) {
      link.flow /= sumLinkOutWeight[link.source];
    }
  }

  for (unsigned int i = 0; i < N; ++i) {
    nodeFlow[i] = (s[i] + t(i)) / (sum_s + sum_t);
  }

  nodeTeleportFlow.assign(numNodes, 0.0);
  for (unsigned int i = 0; i < N; ++i) {
    nodeTeleportFlow[i] = nodeFlow[i] * alpha[i];
  }

  for (auto& link : flowLinks) {
    // 1 - alpha before the inflation above
    double beta = 1 - alpha[link.source] * (config.noSelfLinks ? 1 - nodeTeleportWeights[link.source] : 1);
    // Both directions of an undirected link, but a self-link has only one, as in
    // calcUndirectedFlow (#1452).
    const double numDirections = link.source != link.target ? 2 : 1;
    link.flow *= beta * nodeFlow[link.source] * numDirections;
  }
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
void FlowCalculator::calcUndirectedRegularizedMultilayerFlow(const StateNetwork& network, const Config& config)
{
  (void)network;
  (void)config;
  throw std::runtime_error("Undirected regularized multilayer flow is not implemented.");
}
#endif // INFOMAP_FEATURE_REGULARIZED_MULTILAYER

void FlowCalculator::calcDirectedBipartiteFlow(const StateNetwork& network, const Config& config) noexcept
{
  m_flowMethod = "directed bipartite links";
  m_teleportation = fmt::format(FMT_STRING("{}, to {}"), config.recordedTeleportation ? "recorded" : "unrecorded", config.teleportToNodes ? "nodes" : "links");

  const auto bipartiteStartId = network.bipartiteStartId();

  if (config.teleportToNodes) {
    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) {
      if (node.id < bipartiteStartId) {
        nodeTeleportWeights[nodeIndex] = node.weight;
      }
    });
  } else {
    // Teleport proportionally to out-degree, or in-degree if recorded teleportation.
    // Two-step degree: sum of products between incoming and outgoing links from bipartite nodes

    if (config.recordedTeleportation) {
      for (auto link = begin(flowLinks) + bipartiteLinkStartIndex; link != end(flowLinks); ++link) {
        // target is an ordinary node
        nodeTeleportWeights[link->target] += link->flow;
      }
    } else {
      // Unrecorded teleportation

      for (auto link = begin(flowLinks); link != begin(flowLinks) + bipartiteLinkStartIndex; ++link) {
        // source is an ordinary node
        nodeTeleportWeights[link->source] += link->flow;
      }
    }
  }

  normalize(nodeTeleportWeights);

  nodeFlow = nodeTeleportWeights;

  // Normalize link weights with respect to its source nodes total out-link weight;
  for (auto& link : flowLinks) {
    if (sumLinkOutWeight[link.source] > 0) {
      link.flow /= sumLinkOutWeight[link.source];
    }
  }

  std::vector<double> nodeFlowTmp(numNodes, 0.0);
  double danglingRank;

  // Calculate two-step PageRank
  const auto iteration = [&](const auto iter, const double alpha, const double beta) {
    danglingRank = accumulateDanglingRank();

    // Flow from teleportation
    const auto teleportationFlow = alpha + beta * danglingRank;
    for (unsigned int i = 0; i < bipartiteStartIndex; ++i) {
      nodeFlowTmp[i] = teleportationFlow * nodeTeleportWeights[i];
    }

    for (unsigned int i = bipartiteStartIndex; i < numNodes; ++i) {
      nodeFlowTmp[i] = 0.0;
    }

    // Flow from links
    // First step
    for (auto link = begin(flowLinks); link != begin(flowLinks) + bipartiteLinkStartIndex; ++link) {
      nodeFlow[link->target] += beta * link->flow * nodeFlow[link->source];
    }

    // The flow that reaches a feature without links back teleports, as from a dangling
    // primary node. The dangling rank above does not cover it, as feature flow is 0
    // between iterations.
    double danglingFeatureFlow = 0.0;
    for (const auto i : danglingIndices) {
      if (i >= bipartiteStartIndex) {
        danglingFeatureFlow += nodeFlow[i];
      }
    }
    for (unsigned int i = 0; i < bipartiteStartIndex; ++i) {
      nodeFlowTmp[i] += danglingFeatureFlow * nodeTeleportWeights[i];
    }

    // Second step back to primary nodes
    for (auto link = begin(flowLinks) + bipartiteLinkStartIndex; link != end(flowLinks); ++link) {
      nodeFlowTmp[link->target] += link->flow * nodeFlow[link->source];
    }

    // Update node flow from the power iteration above and check if converged
    double nodeFlowDiff = -1.0;
    double error = 0.0;
    for (unsigned int i = 0; i < bipartiteStartIndex; ++i) {
      nodeFlowDiff += nodeFlowTmp[i];
      error += std::abs(nodeFlowTmp[i] - nodeFlow[i]);
    }

    nodeFlow = nodeFlowTmp;

    // Normalize if needed
    if (std::abs(nodeFlowDiff) > 1.0e-10) {
      Console::detail(1, "normalizing ranks after {} power iterations with error {:g}", iter, nodeFlowDiff);
      normalize(nodeFlow, nodeFlowDiff + 1.0);
    }

    return error;
  };

  const auto result = powerIterate(config, nodeFlow, config.teleportationProbability, iteration);
  recordPageRank(result.iterations, result.error, result.converged, result.rate, result.acceleratedIterations);

  double sumNodeRank = 1.0;
  const double beta = config.recordedTeleportation ? result.beta : 1.0;

  // The feature flow of the final primary flow. The power iteration resets it to 0 at the
  // end of each iteration, and the feature -> primary links need it below: without it,
  // recorded teleportation gave every one of them zero flow (#1310).
  for (auto link = begin(flowLinks); link != begin(flowLinks) + bipartiteLinkStartIndex; ++link) {
    nodeFlowTmp[link->target] += beta * link->flow * nodeFlowTmp[link->source];
  }

  if (!config.recordedTeleportation) {
    // Take one last power iteration excluding the teleportation and normalize node flow
    // to sum 1.0. The flow that stops at a dangling node never reaches the primary side,
    // so the sum is less than 1 when there is one (#1309).
    sumNodeRank = 1.0 - danglingRank;
    nodeFlow.assign(numNodes, 0.0);

    // Second step back to primary nodes
    for (auto link = begin(flowLinks) + bipartiteLinkStartIndex; link != end(flowLinks); ++link) {
      nodeFlow[link->target] += link->flow * nodeFlowTmp[link->source];
    }
    normalize(nodeFlow);
  }

  // Update the links with their global flow from the PageRank values. The feature flow
  // already includes beta, which is 1 if unrecorded teleportation.
  for (auto link = begin(flowLinks); link != end(flowLinks); ++link) {
    const auto isPrimarySide = link < begin(flowLinks) + bipartiteLinkStartIndex;
    link->flow *= (isPrimarySide ? beta : 1.0) * nodeFlowTmp[link->source] / sumNodeRank;
  }
}

void FlowCalculator::finalize(StateNetwork& network, const Config& config, bool normalizeNodeFlow) noexcept
{
  // Hand the power iteration's outcome to the network so it outlives this calculator.
  network.m_haveFlowConvergence = m_havePageRank;
  network.m_flowConverged = m_pageRankConverged;
  network.m_flowIterations = m_pageRankIterations;
  network.m_flowError = m_pageRankError;
  network.m_flowRate = m_pageRankRate;
  network.m_flowAcceleratedIterations = m_pageRankAcceleratedIterations;

  // TODO: Skip bipartite flow adjustment for directed / rawdir / .. ?
  if (network.isBipartite()) {
    addFlowNote("Using bipartite links");

    if (!config.skipAdjustBipartiteFlow && !config.bipartiteTeleportation) {
      // A node that is not coded has no visit rate, and therefore no teleportation into it
      // either. Clearing the node's flow while leaving its teleport flow and weight behind
      // broke the invariant the enter/exit flow below rests on -- that a node's
      // self-teleportation teleFlow * weight is part of its flow -- so the subtraction ran
      // past zero: with --regularized on examples/networks/bipartite.net the two feature
      // nodes came out at flow 0 and enter/exit -0.02901104907 = -(0.1232969585 *
      // 0.2352941176), and every module containing one inherited a negative enter flow.
      // The two-level index codelength then evaluated to 1.1e-16, charging nothing at all
      // for entering either module (#957).
      const auto uncode = [this](unsigned int nodeIndex) {
        nodeFlow[nodeIndex] = 0.0;
        if (!nodeTeleportFlow.empty())
          nodeTeleportFlow[nodeIndex] = 0.0;
        if (!nodeTeleportWeights.empty())
          nodeTeleportWeights[nodeIndex] = 0.0;
      };

      // Only links between ordinary nodes and feature nodes in bipartite network
      // Don't code feature nodes -> distribute all flow from those to ordinary nodes
      for (auto& link : flowLinks) {
        auto sourceIsFeature = link.source >= bipartiteStartIndex;

        if (sourceIsFeature) {
          nodeFlow[link.target] += link.flow;
          uncode(link.source); // Doesn't matter if done multiple times on each node.
        } else {
          nodeFlow[link.source] += link.flow;
          uncode(link.target); // Doesn't matter if done multiple times on each node.
        }
        // TODO: Should flow double before moving to nodes, does it cancel out in normalization?

        // Markov time 2 on the full network will correspond to markov time 1 between the real nodes.
        link.flow *= 2;
      }
      // TODO: Should flow double before moving to nodes, does it cancel out in normalization?

      // The teleportation that landed on the feature nodes lands on the coded nodes instead.
      // Left as it was, the weights summed to less than 1 (0.618 on
      // examples/networks/bipartite.net with --regularized), so part of the recorded
      // teleportation left every module and entered none, and module enter and exit flow no
      // longer balanced (#1175).
      normalize(nodeTeleportWeights);

      normalizeNodeFlow = true;

    } else if (config.bipartiteTeleportation) {
      for (auto& link : flowLinks) {
        // Markov time 2 on the full network will correspond to markov time 1 between the real nodes.
        link.flow *= 2;
      }
    }
  }

  // Link flow for --multilayer-relax-to-self. calcDirectedRelaxToSelfFlow gave the
  // nodes spread's flow with a two-step walk; the links get the matching two-step
  // (Markov-time-2) treatment so module-exit flows -- and thus the codelength -- match
  // spread. The relax flow from (i,n) crosses to layer j via the inter-layer link
  // (i,n)->(j,n) and then continues along (j,n)'s intra-layer out-links, so keep BOTH:
  // the inter-layer link keeps its own flow (the layer switch, charged to (i,n)'s
  // module when a node's copies are split across modules), and that flow is also
  // relayed onto (j,n)'s intra out-links (the onward step, charged within the target
  // layer). The codelength depends only on node flows and module-exit flows, so the
  // extra within-module relay volume is harmless. This is exact when (j,n) is
  // co-modular with its target-layer neighbours -- always for coherent partitions, and
  // for simple overlaps (e.g. one node shared between two layer-local communities). It
  // is approximate only when those neighbours are cross-community (the relay then
  // charges a second crossing the one-hop spread model does not); reproducing that
  // exactly would need spread's O(L^2*k) links. (Same Markov-time-2 idea as the
  // bipartite handling above.) Multilayer input only: on a state network a link between
  // two states of one physical node is not a layer switch, and relaying its flow gave
  // modules negative enter flow under --regularized (#1191).
  if (config.multilayerRelaxToSelf && config.isMultilayerNetwork() && !network.isBipartite()) {
    std::vector<unsigned int> physId(numNodes, 0);
    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) { physId[nodeIndex] = node.physicalId; });
    std::vector<std::vector<unsigned int>> outLinks(numNodes);
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      outLinks[flowLinks[k].source].push_back(k);
    }
    std::vector<double> delta(flowLinks.size(), 0.0);
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      const auto& link = flowLinks[k];
      const bool interLayer = physId[link.source] == physId[link.target] && link.source != link.target;
      if (!interLayer) {
        continue;
      }
      const unsigned int t = link.target;
      double sumIntra = 0.0;
      for (const auto l : outLinks[t]) {
        if (physId[flowLinks[l].target] != physId[t]) {
          sumIntra += flowLinks[l].flow;
        }
      }
      if (sumIntra <= 0.0) {
        continue; // dangling target: leave the inter-layer link as is
      }
      const double f = link.flow;
      for (const auto l : outLinks[t]) {
        if (physId[flowLinks[l].target] != physId[t]) {
          delta[l] += f * flowLinks[l].flow / sumIntra;
        }
      }
      // The inter-layer link keeps its own flow (the layer switch); it is not dropped.
    }
    for (unsigned int k = 0; k < flowLinks.size(); ++k) {
      flowLinks[k].flow += delta[k];
    }
  }

  if (config.useNodeWeightsAsFlow) {
    addFlowNote("Using node weights as flow");

    forEachNode(network.nodes(), [&](const StateNetwork::StateNode& node, unsigned int nodeIndex) { nodeFlow[nodeIndex] = node.weight; });

    normalizeNodeFlow = true;
  }

  if (normalizeNodeFlow) {
    normalize(nodeFlow);
  }

  // Write back flow to network
  double sumNodeFlow = 0.0;
  double sumLinkFlow = 0.0;
  unsigned int linkIndex = 0;
  auto featureLinkIndex = bipartiteLinkStartIndex;

  if (network.haveImplicitLinks()) {
    // The flow is on the network already, as the two flow scales of each node
    sumLinkFlow = network.sumLinkFlow();
  } else {
    network.forEachLink([&](unsigned int srcIdx, unsigned int, double, double& flow) {
      if (network.isBipartite() && network.nodeId(srcIdx) >= network.bipartiteStartId()) {
        flow = flowLinks[featureLinkIndex++].flow;
      } else {
        flow = flowLinks[linkIndex++].flow;
      }
      sumLinkFlow += flow;
    });
  }

  const bool teleportsWithinLayers = config.isMultilayerNetwork() && config.regularized;

  sumTeleFlow = 0.0;

  unsigned int networkIndex = 0;
  for (auto& nodeIt : network.m_nodes) {
    auto& node = nodeIt.second;
    const auto srcIdx = networkIndex++;
    const auto nodeIndex = nodeIndices[srcIdx];
    node.flow = nodeFlow[nodeIndex];
    node.teleportWeight = nodeTeleportWeights[nodeIndex];
    node.teleFlow = !nodeTeleportFlow.empty() ? nodeTeleportFlow[nodeIndex] : nodeFlow[nodeIndex] * (nodeOutDegree[nodeIndex] == 0 ? 1 : config.teleportationProbability);
    node.teleportsWithinLayer = teleportsWithinLayers;
    // What is teleported between the layers
    const double teleFlow = teleportsWithinLayers ? 0.0 : node.teleFlow;
    node.enterFlow = node.flow;
    node.exitFlow = node.flow;

    if (!config.noSelfLinks) {
      // Remove self-teleportation flow
      node.enterFlow -= teleFlow * node.teleportWeight;
      node.exitFlow -= teleFlow * node.teleportWeight;

      // Remove self-link flow
      unsigned int norm = config.isUndirectedFlow() ? 2 : 1;
      for (unsigned int e = network.m_linkOffsets[srcIdx]; e < network.m_linkOffsets[srcIdx + 1]; ++e) {
        if (network.m_linkTargets[e] == srcIdx) { // self-link: target index == source index
          node.enterFlow -= network.m_linkFlows[e] / norm;
          node.exitFlow -= network.m_linkFlows[e] / norm;
          break;
        }
      }
    }

    sumTeleFlow += teleFlow;
    sumNodeFlow += node.flow;
  }

  // Enter/exit flow
  if (enterFlow.empty()) {
    if (!config.isUndirectedClustering() && !config.usesRegularizedFlow()) {
      enterFlow.assign(numNodes, 0);
      exitFlow.assign(numNodes, 0);
      double alpha = config.teleportationProbability;
      double sumDanglingFlow = 0.0;
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (nodeOutDegree[i] == 0) {
          sumDanglingFlow += nodeFlow[i];
        }
      }
      networkIndex = 0;
      for (const auto& nodeIt : network.nodes()) {
        const auto& node = nodeIt.second;
        const auto srcIdx = networkIndex++;
        const auto sourceIndex = nodeIndices[srcIdx];
        double danglingFlow = network.isDangling(srcIdx) ? node.flow : 0.0;
        if (config.recordsTeleportation()) {
          // Don't let self-teleportation add to the enter/exit flow (i.e. multiply with (1.0 - node.data.teleportWeight))
          exitFlow[sourceIndex] += alpha * node.flow * (1.0 - node.teleportWeight);
          enterFlow[sourceIndex] += (alpha * (1.0 - node.flow) + (1 - alpha) * (sumDanglingFlow - danglingFlow)) * node.teleportWeight;
        }
        for (unsigned int e = network.m_linkOffsets[srcIdx]; e < network.m_linkOffsets[srcIdx + 1]; ++e) {
          const auto targetIndex = nodeIndices[network.m_linkTargets[e]];
          exitFlow[sourceIndex] += network.m_linkFlows[e];
          enterFlow[targetIndex] += network.m_linkFlows[e];
        }
        if (network.haveImplicitLinks()) {
          // Links in factored form are not in the arrays above
          exitFlow[sourceIndex] += implicitLinkExitFlow[srcIdx];
          enterFlow[sourceIndex] += implicitLinkEnterFlow[srcIdx];
        }
      }
    } else if (config.usesRegularizedFlow() && !config.isMultilayerNetwork()) {
      // The links plus the teleportation to and from other nodes, as
      // InfomapBase::initEnterExitFlow() sets them on the leaves (#1189).
      enterFlow.assign(numNodes, 0);
      exitFlow.assign(numNodes, 0);
      const bool undirectedLinks = config.isUndirectedClustering();
      networkIndex = 0;
      for (const auto& nodeIt : network.nodes()) {
        const auto& node = nodeIt.second;
        const auto srcIdx = networkIndex++;
        const auto sourceIndex = nodeIndices[srcIdx];
        exitFlow[sourceIndex] += node.teleFlow * (1.0 - node.teleportWeight);
        enterFlow[sourceIndex] += (sumTeleFlow - node.teleFlow) * node.teleportWeight;
        for (unsigned int e = network.m_linkOffsets[srcIdx]; e < network.m_linkOffsets[srcIdx + 1]; ++e) {
          if (network.m_linkTargets[e] == srcIdx)
            continue;
          const auto targetIndex = nodeIndices[network.m_linkTargets[e]];
          const double flow = undirectedLinks ? network.m_linkFlows[e] / 2 : network.m_linkFlows[e];
          exitFlow[sourceIndex] += flow;
          enterFlow[targetIndex] += flow;
          if (undirectedLinks) {
            exitFlow[targetIndex] += flow;
            enterFlow[sourceIndex] += flow;
          }
        }
      }
    }
  }

  // Save enter/exit flow on nodes
  if (!enterFlow.empty()) {
    forEachNode(network.m_nodes, [&](StateNetwork::StateNode& node, unsigned int nodeIndex) {
      node.enterFlow = enterFlow[nodeIndex];
      node.exitFlow = exitFlow[nodeIndex];
    });
  }

  Console console;
  console.section("Flow");
  console.metric("Model", io::stringify(config.flowModel));
  console.metric("Method", m_flowMethod.empty() ? "standard" : m_flowMethod);
  if (!m_teleportation.empty())
    console.metric("Teleportation", m_teleportation);
  if (m_havePageRank) {
    console.metric(m_pageRankConverged ? "PageRank" : "PageRank warning",
                   fmt::format(FMT_STRING("{} iterations, error {}"), m_pageRankIterations, io::toPrecision(m_pageRankError)));
  }
  for (const auto& note : m_flowNotes)
    console.status("Note", note);
  console.metric("Node flow sum", io::toPrecision(sumNodeFlow));
  console.metric("Link flow sum", io::toPrecision(sumLinkFlow));
}

} // namespace infomap
