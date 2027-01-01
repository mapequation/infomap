/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MEMORY_TELEPORTATION_H_
#define MEMORY_TELEPORTATION_H_

#include "../utils/Range.h"

#include <cstddef>
#include <vector>

namespace infomap {

/**
 * The teleportation of a memory network, which lands by what the state nodes remember.
 *
 * What a state of a physical node j teleports away lands on the states of each physical node k. If some
 * of them remember j, those share it by the weights of that memory. Otherwise all states of k share it,
 * each by its own weight.
 *
 * That is a rate for each two states. Of a set of states, such as a module, the map equation needs only
 * a few sums for each physical node: see Part. MemoryTeleportVisit gives the flow between two sets.
 */
class MemoryTeleportation {
public:
  struct State {
    unsigned int physicalNode = 0; // numbered from 0
    double flow = 0.0; // that it teleports away
    double weight = 0.0; // The share that lands on it from a node that no state of its physical node remembers
  };

  struct Memory {
    unsigned int physicalNode = 0; // that is remembered
    double weight = 0.0; // The share that lands on the state from there
  };

  // The sums over a set of states for one physical node. A list of them is by ascending physical node.
  struct Part {
    unsigned int physicalNode = 0;
    unsigned int count = 0; // The terms in the sums, to know when none is left
    double flow = 0.0; // of the states there
    double weight = 0.0; // of the states there
    double memory = 0.0; // The weight of the memories of the node, which any state in the set can have

    Part& operator+=(const Part& other)
    {
      count += other.count;
      flow += other.flow;
      weight += other.weight;
      memory += other.memory;
      return *this;
    }
    Part& operator-=(const Part& other)
    {
      count -= other.count;
      flow -= other.flow;
      weight -= other.weight;
      memory -= other.memory;
      return *this;
    }
  };
  using Parts = std::vector<Part>;

  // Those of state i are the memories from memoryStart[i] up to memoryStart[i + 1]
  MemoryTeleportation(unsigned int numPhysicalNodes, std::vector<State> states, std::vector<unsigned int> memoryStart, std::vector<Memory> memories);

  unsigned int numPhysicalNodes() const { return static_cast<unsigned int>(m_physicalNodes.size()); }

  // The states by their index in the network
  const std::vector<State>& states() const { return m_states; }
  Range<const Memory*> memoriesOf(unsigned int state) const { return rowOf(m_memories, m_memoryStart, state); }

  // The physical nodes that remember this one, and those that it remembers
  Range<const unsigned int*> remembering(unsigned int physicalNode) const { return rowOf(m_remembering, m_rememberingStart, physicalNode); }
  Range<const unsigned int*> rememberedBy(unsigned int physicalNode) const { return rowOf(m_remembered, m_rememberedStart, physicalNode); }

  // Add those of a state to the end of a list, which then needs sumParts()
  void addParts(unsigned int state, Parts& parts) const;
  // Put the list in order, with one part for each physical node
  static void sumParts(Parts& parts);

  // Add what teleports into and out of a set of states, from and to all states that are not in it
  void addEnterExitFlow(const Parts& parts, double& enter, double& exit) const;

private:
  // Between a physical node and all states
  struct Totals {
    double flow = 0.0; // that its states teleport away
    double landing = 0.0; // The share of it that lands on any state
    double arriving = 0.0; // What lands on its states by their weight, for a weight of 1
  };

  void pairPhysicalNodes();
  void sumOverAllStates();

  std::vector<State> m_states;
  std::vector<unsigned int> m_memoryStart;
  std::vector<Memory> m_memories;
  std::vector<unsigned int> m_rememberingStart, m_remembering;
  std::vector<unsigned int> m_rememberedStart, m_remembered;
  std::vector<Totals> m_physicalNodes;
};

/**
 * The teleportation between a set of states and others, one after the other.
 *
 * It has the rates between the set and each physical node ready, so that another set takes one read
 * for each of its parts. A thread can have one at a time.
 */
class MemoryTeleportVisit {
public:
  using Part = MemoryTeleportation::Part;
  using PartRange = Range<const Part*>;

  MemoryTeleportVisit(const MemoryTeleportation& teleportation, PartRange parts);
  ~MemoryTeleportVisit();
  MemoryTeleportVisit(const MemoryTeleportVisit&) = delete;
  MemoryTeleportVisit& operator=(const MemoryTeleportVisit&) = delete;
  MemoryTeleportVisit(MemoryTeleportVisit&&) = delete;
  MemoryTeleportVisit& operator=(MemoryTeleportVisit&&) = delete;

  struct Flow {
    double enter = 0.0; // the visited set, from the other
    double exit = 0.0;
  };

  // To and from a set with those parts, which teleports that flow and has that weight. For the
  // states that are in both, it counts what they teleport to each other and themselves.
  Flow flowBetween(PartRange other, double flow, double weight) const
  {
    Flow between;
    between.enter = m_weight * flow;
    between.exit = m_flow * weight;
    for (const Part& part : other) {
      const Rates& rates = m_rates[part.physicalNode];
      between.enter += rates.enter * part.flow;
      between.exit += rates.exit * part.weight + rates.flow * part.memory;
    }
    return between;
  }
  Flow flowWithin() const { return flowBetween(m_parts, m_flow, m_weight); }

private:
  // Between the visited set and the states of a physical node, on top of what the weights give
  struct Rates {
    double enter = 0.0; // For the flow from there
    double exit = 0.0; // For the weight there
    double flow = 0.0; // For the memory of the node
    bool isSet = false;
  };

  Rates& ratesOf(unsigned int physicalNode);
  static std::vector<Rates>& scratchRates();
  static std::vector<unsigned int>& scratchNodes();

  PartRange m_parts;
  double m_flow = 0.0;
  double m_weight = 0.0;
  std::vector<Rates>& m_rates; // By physical node, and zero between the visits
  std::vector<unsigned int>& m_nodes; // Those with rates
};

} // namespace infomap

#endif // MEMORY_TELEPORTATION_H_
