#include "vendor/doctest.h"

#include "flow/FlowCorrection.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>
#include <vector>

namespace infomap {
namespace test {

  namespace {

    // A walk that follows links, and sometimes teleports to a state drawn with the same
    // probabilities wherever it is
    struct Walk {
      Walk(unsigned int numStates, double maxTeleportationRate, std::mt19937& random) : linkRate(numStates), landing(numStates)
      {
        std::uniform_real_distribution<double> draw(0.0, 1.0);
        for (double& weight : landing)
          weight = draw(random);
        const double sum = std::accumulate(landing.begin(), landing.end(), 0.0);
        for (double& weight : landing)
          weight /= sum;
        for (double& rate : linkRate)
          rate = 1.0 - maxTeleportationRate * std::pow(10.0, -5 * draw(random));
      }

      void addLink(unsigned int source, unsigned int target, double weight) { links.push_back({ source, target, weight }); }

      void normalize()
      {
        std::vector<double> sum(linkRate.size(), 0.0);
        for (const auto& link : links)
          sum[link.source] += link.flow;
        for (auto& link : links)
          link.flow /= sum[link.source];
        for (unsigned int i = 0; i < sum.size(); ++i) {
          if (!(sum[i] > 0.0))
            linkRate[i] = 0.0;
        }
      }

      std::vector<double> step(const std::vector<double>& flow) const
      {
        double teleported = 0.0;
        for (unsigned int i = 0; i < flow.size(); ++i)
          teleported += (1.0 - linkRate[i]) * flow[i];
        std::vector<double> next(flow.size());
        for (unsigned int i = 0; i < flow.size(); ++i)
          next[i] = teleported * landing[i];
        for (const auto& link : links)
          next[link.target] += linkRate[link.source] * link.flow * flow[link.source];
        return next;
      }

      double changeOf(const std::vector<double>& flow) const
      {
        const auto next = step(flow);
        return std::inner_product(flow.begin(), flow.end(), next.begin(), 0.0, std::plus<double>(), [](double a, double b) { return std::abs(a - b); });
      }

      std::vector<flow::FlowLink> links;
      std::vector<double> linkRate;
      std::vector<double> landing;
    };

  } // namespace

  // The landing is the same wherever the walk teleports from. All flow that comes of it is then the
  // stationary flow, which one correction finds if it solves each group of states exactly.
  TEST_CASE("A correction gives the flow of a walk that is caught only in small groups of states [fast][core][flow]")
  {
    std::mt19937 random(1);
    std::uniform_real_distribution<double> draw(0.0, 1.0);
    for (unsigned int sample = 0; sample < 20; ++sample) {
      CAPTURE(sample);
      // Rings of up to 16 states with chords and self-links, and links to later rings. The numbers of
      // the states are shuffled.
      const unsigned int numStates = 200;
      std::vector<unsigned int> number(numStates);
      std::iota(number.begin(), number.end(), 0U);
      std::shuffle(number.begin(), number.end(), random);
      Walk walk(numStates, 0.5, random);
      for (unsigned int first = 0; first < numStates;) {
        const auto size = std::min(numStates - first, static_cast<unsigned int>(1 + random() % 16));
        for (unsigned int i = first; i < first + size; ++i) {
          if (size > 1 || draw(random) < 0.3)
            walk.addLink(number[i], number[first + (i - first + 1) % size], draw(random));
          if (draw(random) < 0.5)
            walk.addLink(number[i], number[first + random() % size], draw(random));
          if (first + size < numStates && draw(random) < 0.3)
            walk.addLink(number[i], number[first + size + random() % (numStates - first - size)], 0.01 * draw(random));
        }
        first += size;
      }
      walk.normalize();

      flow::FlowCorrection correction(walk.links, walk.linkRate);
      const std::vector<double> before(numStates, 1.0 / numStates);
      auto after = walk.step(before);
      REQUIRE(walk.changeOf(after) > 1e-3);
      correction.correct(before, after);
      CHECK(std::accumulate(after.begin(), after.end(), 0.0) == doctest::Approx(1.0));
      CHECK(walk.changeOf(after) < 1e-14);
    }
  }

  TEST_CASE("Corrected steps lead to the flow of a walk that is caught in large groups of states [fast][core][flow]")
  {
    std::mt19937 random(2);
    std::uniform_real_distribution<double> draw(0.0, 1.0);
    for (unsigned int sample = 0; sample < 10; ++sample) {
      CAPTURE(sample);
      // Eight groups of 50 states with links to each other, and weak ones between the groups
      const unsigned int numStates = 400;
      Walk walk(numStates, 1e-4, random);
      for (unsigned int i = 0; i < numStates; ++i) {
        for (unsigned int k = 0; k < 4; ++k)
          walk.addLink(i, i / 50 * 50 + random() % 50, std::pow(10.0, 2 * draw(random)));
        walk.addLink(i, random() % numStates, 1e-3 * draw(random));
      }
      walk.normalize();

      flow::FlowCorrection correction(walk.links, walk.linkRate);
      std::vector<double> flow(numStates, 1.0 / numStates);
      const auto change = [&] { return walk.changeOf(flow); };
      for (unsigned int i = 0; i < 1000; ++i)
        flow = walk.step(flow);
      REQUIRE(change() > 1e-7); // Plain steps are slow here
      std::fill(flow.begin(), flow.end(), 1.0 / numStates);
      for (unsigned int i = 0; i < 40; ++i) {
        const auto before = flow;
        flow = walk.step(before);
        correction.correct(before, flow);
      }
      CHECK(change() < 1e-13);
      CHECK(*std::min_element(flow.begin(), flow.end()) > 0.0);
    }
  }

} // namespace test
} // namespace infomap
