/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOEDGE_H_
#define INFOEDGE_H_

#ifndef SWIG
#include <atomic>
#include <cstddef>
#include <new>
#endif

namespace infomap {

class InfoNode;

/**
 * One entry in a node's list of out-edges or in-edges: the node at the other end
 * and the flow on the link. Each link is listed once at both of its ends, so the
 * search walks a node's links through one block of memory.
 */
struct InfoEdge {
  InfoNode* neighbour;
  double flow;
};

#ifndef SWIG
/**
 * One block for the edges of many nodes, freed by the last node that uses it. The nodes of a
 * level are made together, so their edges can lie in the order of the nodes and need no
 * allocation each.
 */
class SharedEdges {
public:
  static SharedEdges* create(std::size_t numEdges, unsigned int numNodes)
  {
    return ::new (::operator new(sizeof(SharedEdges) + numEdges * sizeof(InfoEdge))) SharedEdges(numNodes);
  }

  InfoEdge* edges() noexcept { return reinterpret_cast<InfoEdge*>(this + 1); }

  // One node less uses the block that has its first edge here. Nodes of one block can be
  // deleted from several threads.
  static void release(InfoEdge* firstEdge) noexcept
  {
    auto* block = reinterpret_cast<SharedEdges*>(firstEdge) - 1;
    if (block->m_numNodes.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      block->~SharedEdges();
      ::operator delete(block);
    }
  }

private:
  explicit SharedEdges(unsigned int numNodes) : m_numNodes(numNodes) {}

  alignas(std::max_align_t) std::atomic<unsigned int> m_numNodes;
};

static_assert(sizeof(SharedEdges) % alignof(InfoEdge) == 0, "The edges start right after the block's header");
#endif

} // namespace infomap

#endif // INFOEDGE_H_
