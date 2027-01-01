/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LAYER_NODES_H_
#define LAYER_NODES_H_

#include "IdMap.h"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <tuple>

namespace infomap {

// A physical node in a layer
struct LayerNode {
  unsigned int layer = 0;
  unsigned int node = 0;
};

// By layer and then by node
inline bool operator<(const LayerNode& a, const LayerNode& b) noexcept { return std::tie(a.layer, a.node) < std::tie(b.layer, b.node); }

/**
 * The state id of each physical node in each layer of a multilayer network, in the order of the
 * layer ids and then of the node ids.
 */
class LayerNodes {
public:
  bool empty() const noexcept { return m_stateIds.empty(); }
  std::size_t size() const noexcept { return m_stateIds.size(); }

  // The state id of the node in the layer, or null if it is not there
  const unsigned int* find(LayerNode node) const
  {
    const auto entry = m_stateIds.find(keyOf(node));
    return entry != m_stateIds.end() ? &entry->second : nullptr;
  }
  // The same between insertions, through a hash index
  const unsigned int* findIndexed(LayerNode node) { return m_stateIds.findIndexed(keyOf(node)); }

  unsigned int at(LayerNode node) const
  {
    const unsigned int* stateId = find(node);
    if (stateId == nullptr)
      throw std::out_of_range("(layer " + std::to_string(node.layer) + ", node " + std::to_string(node.node) + ") is not in the network");
    return *stateId;
  }

  void add(LayerNode node, unsigned int stateId) { m_stateIds.emplace(keyOf(node), stateId); }
  void clear() noexcept { m_stateIds.clear(); }

  // Free what only insertions need, and put the nodes in order, so that threads can read them
  void compact()
  {
    m_stateIds.compact();
    m_stateIds.begin();
  }

  // Call fn(layerNode, stateId) for each node
  template <typename Fn>
  void forEach(Fn&& fn) const
  {
    for (const auto& entry : m_stateIds)
      fn(LayerNode { static_cast<unsigned int>(entry.first >> 32), static_cast<unsigned int>(entry.first & 0xFFFFFFFF) }, entry.second);
  }

private:
  // Ordered as the layer and then the node
  static std::uint64_t keyOf(LayerNode node) noexcept { return std::uint64_t { node.layer } << 32 | node.node; }

  IdMap<unsigned int, std::uint64_t> m_stateIds;
};

} // namespace infomap

#endif // LAYER_NODES_H_
