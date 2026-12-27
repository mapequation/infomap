/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_CALCULATOR_LINKS_H_
#define FLOW_CALCULATOR_LINKS_H_

#include "../network/ImplicitLinks.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace infomap {
namespace detail {

  struct FlowLink {
    unsigned int source;
    unsigned int target;
    double flow;
  };

  // The step probabilities of a walk by target node. A step then only reads scattered
  // memory, where a pass over the links by source also writes to it, and the targets can
  // be shared between threads. Eight targets with the same number of links are summed side
  // by side: the processor works on several sums at once, and the length of the loop is
  // the same from one group to the next. The links of a target keep their order, so the
  // sum at each node, rounding included, does not depend on the grouping or the threads.
  class StepsByTarget {
  public:
    StepsByTarget(const std::vector<FlowLink>& links, unsigned int numNodes)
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
      const auto numGroups = static_cast<int>(m_groups.size()); // signed for OpenMP on MSVC
#ifdef _OPENMP
#pragma omp parallel for schedule(guided, 16) if (m_sources.size() > kMinLinksInParallel)
#endif
      for (int i = 0; i < numGroups; ++i) {
        const auto& group = m_groups[static_cast<std::size_t>(i)];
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
    std::vector<FlowLink>& links;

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

  // Links in factored form (ImplicitLinks), which are not listed: the links
  // to the targets of an intra-layer link u -> t come from u, with its intra value times the
  // weight, and from every state node of u's physical node, with its relax value times it.
  struct FactoredLinks {
    const ImplicitLinks& links;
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
        for (int i = 0; i < numGroups; ++i) {
          const auto group = static_cast<std::size_t>(i);
          double relaxSum = 0.0;
          for (unsigned int k = links.groupOffsets[group]; k < links.groupOffsets[group + 1]; ++k) {
            const unsigned int s = links.groupNodes[k];
            const double relaxFlow = relax[s] * x[s];
            relaxSum += relaxFlow;
          }
          for (unsigned int k = links.groupOffsets[group]; k < links.groupOffsets[group + 1]; ++k) {
            const unsigned int u = links.groupNodes[k];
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

} // namespace detail
} // namespace infomap

#endif // FLOW_CALCULATOR_LINKS_H_
