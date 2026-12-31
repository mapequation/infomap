/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOEDGE_H_
#define INFOEDGE_H_

#include "../utils/Range.h"

#include <cstring>

namespace infomap {

/**
 * One entry in a node's list of out-edges or in-edges: the node at the other end
 * and the flow on the link. Each link is listed once at both of its ends, so the
 * search walks a node's links through one block of memory.
 *
 * The node at the other end is known by its InfoNode::number, its place in the network that the
 * edges are part of. That is ModuleTree::leafNodes() for the edges of leaf nodes, and the top
 * modules for the edges of modules.
 *
 * Most of the memory of a large network is edges, so an edge takes no more than its two values.
 * The flow is then not aligned as a double, and is only given by value.
 */
class InfoEdge {
public:
  unsigned int neighbour;

  InfoEdge() = default;
  InfoEdge(unsigned int neighbour, double flow) noexcept : neighbour(neighbour) { std::memcpy(m_flow, &flow, sizeof(flow)); }

  double flow() const noexcept
  {
    double flow;
    std::memcpy(&flow, m_flow, sizeof(flow));
    return flow;
  }

private:
  unsigned char m_flow[sizeof(double)];
};

static_assert(sizeof(InfoEdge) == 12, "An edge has padding");

using EdgeRange = Range<const InfoEdge*>;

} // namespace infomap

#endif // INFOEDGE_H_
