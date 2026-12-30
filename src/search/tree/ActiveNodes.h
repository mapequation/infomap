/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef ACTIVE_NODES_H_
#define ACTIVE_NODES_H_

#include "../../core/InfoNode.h"
#include "../../utils/infomath.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace infomap {

/**
 * The module index and the dirty flag of each node of the active network, by the number of the
 * node, which is its place in the network.
 *
 * The search reads them for every neighbour of the nodes it visits, and a cache line holds one
 * node but 16 module indices. The nodes keep their own index up to date too.
 */
struct ActiveNodes {
  std::vector<unsigned int> module;
  std::vector<std::uint8_t> dirty; // Whether the search is to visit the node again
  bool areSideBySide = false; // In memory, in the order of the network, as leaf nodes are
};

/**
 * The active network as a sweep reads it. A sweep is compiled for each kind, as it does nothing
 * more often than this: a node that lies side by side with the others is found without reading
 * the list of them.
 */
template <bool SideBySide>
class SweptNodes {
public:
  SweptNodes(const std::vector<InfoNode*>& network, ActiveNodes& nodes) noexcept
      : m_network(network.data()), m_first(network.empty() ? nullptr : network[0]), m_module(nodes.module.data()), m_dirty(nodes.dirty.data()) {}

  InfoNode& at(unsigned int number) const noexcept { return SideBySide ? m_first[number] : *m_network[number]; }

  bool isDirty(unsigned int number) const noexcept { return m_dirty[number] != 0; }
  void setDirty(unsigned int number, bool dirty) const noexcept { m_dirty[number] = dirty ? 1 : 0; }

  unsigned int moduleOf(unsigned int number) const noexcept { return m_module[number]; }

  // The nodes are visited in random order, so on a large network every visit starts by waiting
  // for memory. Ask for what the next visits read in steps, as each one needs the last: the
  // pointer to the node unless its number gives it, the node, and its edges.
  INFOMAP_ALWAYS_INLINE void prefetchVisits(const std::vector<unsigned int>& visits, std::size_t i) const noexcept
  {
    if (i + (SideBySide ? 12 : 24) >= visits.size())
      return;
    if (!SideBySide)
      INFOMAP_PREFETCH(&m_network[visits[i + 24]]);
    at(visits[i + 12]).prefetch();
    at(visits[i + 4]).prefetchEdges();
  }

private:
  InfoNode* const* m_network;
  InfoNode* m_first;
  const unsigned int* m_module;
  std::uint8_t* m_dirty;
};

} // namespace infomap

#endif // ACTIVE_NODES_H_
