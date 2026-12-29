/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PhysicalNodeTable.h"

#include <numeric>

namespace infomap {

void PhysicalNodeTable::init(const FlowGraph& graph, const IdVector<int>& moduleOf, const IdVector<int>* parentOf, int numParents)
{
  int numNodes = graph.numPhysicalNodes;
  if (parentOf != nullptr) {
    numNodes = 0;
    IdVector<int> lastParentOf(graph.numPhysicalNodes, -1);
    IdVector<int> lastNodeOf(graph.numPhysicalNodes, -1);
    m_nodeOfPart.resize(graph.physicalNode.size());
    const Groups units(*parentOf, numParents);
    for (const int unit : units.units()) {
      for (int part = graph.firstPart(unit); part < graph.firstPart(unit + 1); ++part) {
        const int physicalNode = graph.physicalNode[part];
        if (lastParentOf[physicalNode] != (*parentOf)[unit]) {
          lastParentOf[physicalNode] = (*parentOf)[unit];
          lastNodeOf[physicalNode] = numNodes++;
        }
        m_nodeOfPart[part] = lastNodeOf[physicalNode];
      }
    }
  }

  const int numParts = static_cast<int>(graph.physicalNode.size());
  m_firstEntry.assign(numNodes + 1, 0);
  for (int part = 0; part < numParts; ++part)
    ++m_firstEntry[nodeOf(graph, part) + 1];
  std::partial_sum(m_firstEntry.begin(), m_firstEntry.end(), m_firstEntry.begin());
  m_numEntries.assign(numNodes, 0);
  m_entries.resize(numParts);
  for (int unit = 0; unit < graph.n; ++unit) {
    for (int part = graph.firstPart(unit); part < graph.firstPart(unit + 1); ++part)
      add(nodeOf(graph, part), moduleOf[unit], graph.flowOfPart(part));
  }
}

void PhysicalNodeTable::move(const FlowGraph& graph, int unit, int from, int to)
{
  for (int part = graph.firstPart(unit); part < graph.firstPart(unit + 1); ++part) {
    const int node = nodeOf(graph, part);
    if (isInOneUnit(node))
      continue;
    const double flow = graph.flowOfPart(part);
    Entry* const first = m_entries.data() + m_firstEntry[node];
    Entry* const own = std::find_if(first, first + m_numEntries[node], [from](const Entry& entry) { return entry.module == from; });
    own->flow = std::max(0.0, own->flow - flow);
    own->term = infomath::plogp(own->flow);
    if (--own->numUnits == 0)
      *own = first[--m_numEntries[node]];
    add(node, to, flow);
  }
}

void PhysicalNodeTable::add(int node, int module, double flow)
{
  Entry* const first = m_entries.data() + m_firstEntry[node];
  Entry* const last = first + m_numEntries[node];
  Entry* const entry = std::find_if(first, last, [module](const Entry& e) { return e.module == module; });
  if (entry == last) {
    *entry = { module, 1, flow, infomath::plogp(flow) };
    ++m_numEntries[node];
    return;
  }
  ++entry->numUnits;
  entry->flow += flow;
  entry->term = infomath::plogp(entry->flow);
}

} // namespace infomap
