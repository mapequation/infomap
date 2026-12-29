/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PHYSICAL_NODE_TABLE_H_
#define PHYSICAL_NODE_TABLE_H_

#include "FlowGraph.h"

#include <algorithm>
#include <utility>

namespace infomap {

/**
 * The modules that each physical node has state nodes in, with the flow of those, while units move
 * between modules of nodes.
 */
class PhysicalNodeTable {
public:
  struct Entry {
    int module = 0;
    int numUnits = 0;
    double flow = 0.0;
    double term = 0.0; // plogp of the flow
  };

  /**
   * @param parentOf of each unit, where units with different parents are never in the same module.
   * Then a physical node is one node in each parent, which keeps the lists of modules short. Null if
   * the units have no parents.
   */
  void init(const FlowGraph& graph, const IdVector<int>& moduleOf, const IdVector<int>* parentOf, int numParents);

  // Call f(entry, flow) for each module that has a physical node of this unit, if other units have it
  // too, where the flow is that of the node in the unit
  template <typename F>
  INFOMAP_ALWAYS_INLINE inline void forEachShared(const FlowGraph& graph, int unit, F f) const
  {
    for (int part = graph.firstPart(unit), last = graph.firstPart(unit + 1); part < last; ++part) {
      const int node = nodeOf(graph, part);
      if (isInOneUnit(node))
        continue;
      const double flow = graph.flowOfPart(part);
      const Entry* const first = m_entries.data() + m_firstEntry[node];
      for (const Entry* entry = first; entry != first + m_numEntries[node]; ++entry)
        f(*entry, flow);
    }
  }

  // How much longer the codelength gets when a unit no longer shares the codeword of a physical node
  // with the module that it leaves, and when it starts to share the one of the module that it joins
  static double changeOfLeaving(const Entry& own, double flow) { return own.term - infomath::plogp(std::max(0.0, own.flow - flow)) - infomath::plogp(flow); }
  static double changeOfJoining(const Entry& other, double flow) { return other.term + infomath::plogp(flow) - infomath::plogp(other.flow + flow); }

  void move(const FlowGraph& graph, int unit, int from, int to);

private:
  int nodeOf(const FlowGraph& graph, int part) const { return m_nodeOfPart.empty() ? graph.physicalNode[part] : m_nodeOfPart[part]; }
  bool isInOneUnit(int node) const { return m_firstEntry[node + 1] - m_firstEntry[node] == 1; }
  void add(int node, int module, double flow);

  IdVector<int> m_nodeOfPart; // Only with parents
  // The entries of a node start at m_firstEntry[node], with room for one for each unit that has it
  IdVector<int> m_firstEntry { 0 };
  IdVector<int> m_numEntries;
  IdVector<Entry> m_entries;
};

} // namespace infomap

#endif // PHYSICAL_NODE_TABLE_H_
