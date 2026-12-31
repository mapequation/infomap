#include "vendor/doctest.h"

#include "network/MemoryTeleportation.h"

#include <random>
#include <set>
#include <utility>
#include <vector>

namespace infomap {
namespace test {

  namespace {

    using States = std::vector<unsigned int>;

    // Random states, with what they remember and what lands on them drawn at random too
    MemoryTeleportation makeTeleportation(unsigned int numPhysicalNodes, unsigned int numStates, double memoryRate, std::mt19937& random)
    {
      std::uniform_real_distribution<double> draw(0.0, 1.0);
      std::vector<MemoryTeleportation::State> states;
      std::vector<unsigned int> memoryStart { 0 };
      std::vector<MemoryTeleportation::Memory> memories;
      for (unsigned int i = 0; i < numStates; ++i) {
        states.push_back({ i < numPhysicalNodes ? i : static_cast<unsigned int>(random() % numPhysicalNodes), draw(random), draw(random) });
        for (unsigned int node = 0; node < numPhysicalNodes; ++node) {
          if (draw(random) < memoryRate)
            memories.push_back({ node, draw(random) });
        }
        memoryStart.push_back(static_cast<unsigned int>(memories.size()));
      }
      return { numPhysicalNodes, std::move(states), std::move(memoryStart), std::move(memories) };
    }

    // What each state teleports to each other one, from the definition
    std::vector<std::vector<double>> flowBetweenStates(const MemoryTeleportation& teleportation)
    {
      const auto& states = teleportation.states();
      std::set<std::pair<unsigned int, unsigned int>> isRemembered; // The first node by a state of the second
      for (unsigned int i = 0; i < states.size(); ++i) {
        for (const auto& memory : teleportation.memoriesOf(i))
          isRemembered.emplace(memory.physicalNode, states[i].physicalNode);
      }
      std::vector<std::vector<double>> flow(states.size(), std::vector<double>(states.size(), 0.0));
      for (unsigned int from = 0; from < states.size(); ++from) {
        for (unsigned int to = 0; to < states.size(); ++to) {
          if (isRemembered.count({ states[from].physicalNode, states[to].physicalNode }) == 0)
            flow[from][to] = states[from].flow * states[to].weight;
          for (const auto& memory : teleportation.memoriesOf(to)) {
            if (memory.physicalNode == states[from].physicalNode)
              flow[from][to] += states[from].flow * memory.weight;
          }
        }
      }
      return flow;
    }

    double sumBetween(const std::vector<std::vector<double>>& flow, const States& from, const States& to)
    {
      double sum = 0.0;
      for (const unsigned int a : from) {
        for (const unsigned int b : to)
          sum += flow[a][b];
      }
      return sum;
    }

    // The sums over the parts of a set of states, as the visit wants them
    struct Set {
      Set(const MemoryTeleportation& teleportation, const States& states)
      {
        for (const unsigned int state : states) {
          teleportation.addParts(state, parts);
          flow += teleportation.states()[state].flow;
          weight += teleportation.states()[state].weight;
        }
        MemoryTeleportation::sumParts(parts);
      }
      MemoryTeleportVisit::PartRange range() const { return { parts.data(), parts.data() + parts.size() }; }

      MemoryTeleportation::Parts parts;
      double flow = 0.0;
      double weight = 0.0;
    };

  } // namespace

  TEST_CASE("The parts of two sets of states give the teleportation between them [fast][core][flow][mem]")
  {
    std::mt19937 random(123);
    // From states that remember nothing to states that remember most nodes
    for (const double memoryRate : { 0.0, 0.1, 0.4, 0.9 }) {
      CAPTURE(memoryRate);
      const auto teleportation = makeTeleportation(6, 20, memoryRate, random);
      const auto flow = flowBetweenStates(teleportation);

      std::vector<States> modules(4);
      for (unsigned int state = 0; state < 20; ++state)
        modules[state < 4 ? state : random() % 4].push_back(state);
      for (const States& module : modules) {
        const Set set(teleportation, module);
        for (std::size_t i = 1; i < set.parts.size(); ++i)
          CHECK(set.parts[i - 1].physicalNode < set.parts[i].physicalNode);

        double enter = 0.0;
        double exit = 0.0;
        {
          const MemoryTeleportVisit visit(teleportation, set.range());
          CHECK(visit.flowWithin().enter == doctest::Approx(sumBetween(flow, module, module)));
          CHECK(visit.flowWithin().exit == doctest::Approx(sumBetween(flow, module, module)));
          for (const States& other : modules) {
            const Set otherSet(teleportation, other);
            const auto between = visit.flowBetween(otherSet.range(), otherSet.flow, otherSet.weight);
            CHECK(between.enter == doctest::Approx(sumBetween(flow, other, module)));
            CHECK(between.exit == doctest::Approx(sumBetween(flow, module, other)));
            if (&other != &module) {
              enter += between.enter;
              exit += between.exit;
            }
          }
        }
        double enterFlow = 1.0; // It adds to what is there
        double exitFlow = 2.0;
        teleportation.addEnterExitFlow(set.parts, enterFlow, exitFlow);
        CHECK(enterFlow == doctest::Approx(1.0 + enter));
        CHECK(exitFlow == doctest::Approx(2.0 + exit));
      }
    }
  }

  TEST_CASE("All states together teleport nothing out [fast][core][flow][mem]")
  {
    std::mt19937 random(7);
    const auto teleportation = makeTeleportation(5, 12, 0.3, random);
    States all;
    for (unsigned int state = 0; state < 12; ++state)
      all.push_back(state);
    const Set set(teleportation, all);
    double enter = 0.0;
    double exit = 0.0;
    teleportation.addEnterExitFlow(set.parts, enter, exit);
    CHECK(enter == doctest::Approx(0.0).epsilon(1e-12));
    CHECK(exit == doctest::Approx(0.0).epsilon(1e-12));
  }

} // namespace test
} // namespace infomap
