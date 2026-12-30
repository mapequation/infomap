/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef DENSE_NODES_H_
#define DENSE_NODES_H_

#include "../../core/ModuleTree.h"
#include "../../utils/infomath.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace infomap {

/**
 * The module index and the dirty flag of each node of a large active network, by the place of the
 * node in memory.
 *
 * The search reads them for every neighbour of the nodes it visits, and a cache line holds one
 * node but 16 module indices. The nodes keep their own index up to date, but not their own flag.
 */
struct DenseNodes {
  NodeBlock block; // Where the nodes are, empty when not in use
  bool inNetworkOrder = false; // The node at position i of the network is at place i of the block
  std::vector<unsigned int> module;
  std::vector<std::uint8_t> dirty;

  bool inUse() const noexcept { return block.first != nullptr; }

  // Only when in use
  std::size_t placeOf(const InfoNode& node) const noexcept { return block.placeOf(node); }

  unsigned int moduleOf(const InfoNode& node) const noexcept { return inUse() ? module[placeOf(node)] : node.index; }
};

/**
 * The active network as a sweep reads it: from the arrays of DenseNodes, or from the nodes
 * themselves. A sweep is compiled for each, as it does nothing more often than this. Node is the
 * type of the nodes when they are dense: InfoNode for leaf nodes or ModuleNode, and else void.
 *
 * The nodes are known by their places, which are places in memory when they are dense, and
 * places in the network when they are not.
 */
template <typename Node>
class SweptNodes {
  static constexpr bool Dense = !std::is_void<Node>::value;
  using NodeInBlock = std::conditional_t<Dense, Node, InfoNode>;

public:
  SweptNodes(const std::vector<InfoNode*>& network, DenseNodes& dense) noexcept
      : m_network(network.data()), m_block(dense.block), m_module(dense.module.data()), m_dirty(dense.dirty.data()), m_inNetworkOrder(!Dense || dense.inNetworkOrder) {}

  unsigned int placeInNetwork(unsigned int i) const noexcept { return m_inNetworkOrder ? i : static_cast<unsigned int>(placeInBlock(*m_network[i])); }

  InfoNode& at(unsigned int place) const noexcept { return Dense ? static_cast<NodeInBlock*>(m_block.first)[place] : *m_network[place]; }

  bool isDirty(unsigned int place) const noexcept { return Dense ? m_dirty[place] != 0 : m_network[place]->dirty; }

  void setDirty(InfoNode& node, bool dirty) const noexcept
  {
    if (Dense)
      m_dirty[placeInBlock(node)] = dirty ? 1 : 0;
    else
      node.dirty = dirty;
  }

  unsigned int moduleOf(const InfoNode& node) const noexcept { return Dense ? m_module[placeInBlock(node)] : node.index; }

  // The nodes are visited in random order, so on a large network every visit starts by waiting
  // for memory. Ask for what the next visits read in steps, as each one needs the last: the
  // pointer to the node unless its place gives it, the node, and its edges.
  INFOMAP_ALWAYS_INLINE void prefetchVisits(const std::vector<unsigned int>& visits, std::size_t i) const noexcept
  {
    if (i + (Dense ? 12 : 24) >= visits.size())
      return;
    if (!Dense)
      INFOMAP_PREFETCH(&m_network[visits[i + 24]]);
    at(visits[i + 12]).prefetch();
    at(visits[i + 4]).prefetchEdges();
  }

private:
  std::size_t placeInBlock(const InfoNode& node) const noexcept { return m_block.template placeOf<NodeInBlock>(node); }

  InfoNode* const* m_network;
  NodeBlock m_block;
  const unsigned int* m_module;
  std::uint8_t* m_dirty;
  bool m_inNetworkOrder;
};

} // namespace infomap

#endif // DENSE_NODES_H_
