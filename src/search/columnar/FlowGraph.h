/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_GRAPH_H_
#define FLOW_GRAPH_H_

#include "../../core/ColumnarIds.h"
#include "../../core/IdVector.h"
#include "../../utils/infomath.h"

#include <cstddef>
#include <cstdint>

namespace infomap {

struct ColumnarLevel;

enum class UnitKind : std::uint8_t {
  nodes, // Or groups of nodes: a module of them has a codebook with their flow
  modules // A module of them has a codebook with their enter flow
};

/**
 * The units of one level of a GroupSearch, which are nodes or modules, and the links between them.
 *
 * The codelength only depends on the flow in both directions between two units taken together. So a
 * link is stored once at each of its ends with that flow, as a float, in 8 bytes for each end. The
 * flow that enters and exits a unit is kept with full precision.
 */
struct FlowGraph {
  int n = 0; // The number of units

  // The links of unit u are those from firstLink[u] up to firstLink[u + 1]
  IdVector<unsigned int> firstLink;
  IdVector<int> neighbour;
  IdVector<float> linkFlow; // Empty if all links have the same flow
  double sameLinkFlow = 0.0;

  // The flow of a node or a group of nodes. For a module, how often the codewords of the units in it are
  // used: the sum of the flow of its nodes, or of the enter flow of its modules.
  IdVector<double> flow;
  IdVector<double> exit;
  IdVector<double> enter; // Empty if as much flow enters each unit as exits it
  IdVector<int> numUnits; // How many units of the level below that it has. Empty if that is one for all.

  // The state nodes of a physical node share a codeword where they are in the same module of nodes. The
  // parts of unit u are the physical nodes in it, from firstPart(u) up to firstPart(u + 1).
  int numPhysicalNodes = 0;
  IdVector<int> firstPartOf; // Empty if each unit has one part
  IdVector<int> physicalNode; // Of each part. Empty if there are no state nodes.
  IdVector<double> partFlow; // Empty if each unit has one part, with the flow of the unit
  IdVector<double> codewordTerm; // For each module, minus the sum of plogp of the flow of its parts

  bool isUndirected() const noexcept { return enter.empty(); }
  double enterOf(int unit) const { return enter.empty() ? exit[unit] : enter[unit]; }
  double totalEnterFlow() const;
  // How often the codeword of the unit itself is used
  double useOf(int unit, UnitKind kind) const { return kind == UnitKind::modules ? enterOf(unit) : flow[unit]; }

  bool havePhysicalNodes() const noexcept { return !physicalNode.empty(); }
  int firstPart(int unit) const { return firstPartOf.empty() ? unit : firstPartOf[unit]; }
  double flowOfPart(int part) const { return partFlow.empty() ? flow[part] : partFlow[part]; }

  // Call f(neighbour, flow) for each link of the unit
  template <typename F>
  INFOMAP_ALWAYS_INLINE inline void forEachLink(int unit, F f) const
  {
    const unsigned int last = firstLink[unit + 1];
    if (linkFlow.empty()) {
      for (unsigned int link = firstLink[unit]; link < last; ++link)
        f(neighbour[link], sameLinkFlow);
    } else {
      for (unsigned int link = firstLink[unit]; link < last; ++link)
        f(neighbour[link], static_cast<double>(linkFlow[link]));
    }
  }

  // Bring what a loop over units in random order will read into the cache: first where the links of a
  // unit are, then the links, and last the modules at their other ends
  INFOMAP_ALWAYS_INLINE inline void prefetchPlaceOfLinks(int unit) const { INFOMAP_PREFETCH(firstLink.data() + unit); }
  INFOMAP_ALWAYS_INLINE inline void prefetchLinks(int unit) const
  {
    INFOMAP_PREFETCH(neighbour.data() + firstLink[unit]);
    if (!linkFlow.empty())
      INFOMAP_PREFETCH(linkFlow.data() + firstLink[unit]);
  }
  INFOMAP_ALWAYS_INLINE inline void prefetchNeighbours(int unit, const IdVector<int>& moduleOf) const
  {
    constexpr unsigned int maxLinks = 16;
    const unsigned int first = firstLink[unit];
    const unsigned int last = firstLink[unit + 1] < first + maxLinks ? firstLink[unit + 1] : first + maxLinks;
    for (unsigned int link = first; link < last; ++link)
      INFOMAP_PREFETCH(moduleOf.data() + neighbour[link]);
  }

  // Give unit order[i] the number i
  void reorder(const IdVector<int>& order);
};

/**
 * The nodes of a network.
 * @param isUndirected whether as much flow enters each node as exits it
 * @param physicalNodes of each state node, numbered from 0, or empty for a network without state nodes
 */
FlowGraph makeFlowGraph(const ColumnarLevel& leaves, bool isUndirected, const IdVector<int>& physicalNodes);

/**
 * How the units of a graph are divided into modules.
 */
struct UnitModules {
  IdVector<int> moduleOf; // For each unit
  int numModules = 0;
};

/**
 * The modules as the units of a new graph.
 * @param parentOf links between units with different parents are left out. Null to keep all links.
 * @param withLinks false leaves out all links, where only the flow of the modules is needed
 */
FlowGraph aggregate(const FlowGraph& graph, UnitKind kind, const UnitModules& modules, const IdVector<int>* parentOf = nullptr, bool withLinks = true);

/**
 * Some of the units of a graph, with the links between those that have the same parent.
 * @param numberOf of each unit in the new graph, or -1 for one that is left out
 */
FlowGraph selectUnits(const FlowGraph& graph, const IdVector<int>& units, const IdVector<int>& numberOf, const IdVector<int>& parentOf);

} // namespace infomap

#endif // FLOW_GRAPH_H_
