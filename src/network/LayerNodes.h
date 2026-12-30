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

namespace infomap {

/**
 * The state id of each physical node in each layer of a multilayer network, in the order of the
 * layer ids and then of the node ids.
 */
class LayerNodes {
public:
  bool empty() const noexcept { return m_stateIds.empty(); }
  std::size_t size() const noexcept { return m_stateIds.size(); }

  // The state id of the node in the layer, or null if it is not there
  const unsigned int* find(unsigned int layerId, unsigned int nodeId) const
  {
    const auto entry = m_stateIds.find(keyOf(layerId, nodeId));
    return entry != m_stateIds.end() ? &entry->second : nullptr;
  }
  // The same between insertions, through a hash index
  const unsigned int* findIndexed(unsigned int layerId, unsigned int nodeId) { return m_stateIds.findIndexed(keyOf(layerId, nodeId)); }

  unsigned int at(unsigned int layerId, unsigned int nodeId) const
  {
    const unsigned int* stateId = find(layerId, nodeId);
    if (stateId == nullptr)
      throw std::out_of_range("(layer " + std::to_string(layerId) + ", node " + std::to_string(nodeId) + ") is not in the network");
    return *stateId;
  }

  void add(unsigned int layerId, unsigned int nodeId, unsigned int stateId) { m_stateIds.emplace(keyOf(layerId, nodeId), stateId); }
  void clear() noexcept { m_stateIds.clear(); }

  // Free what only insertions need, and put the nodes in order, so that threads can read them
  void compact()
  {
    m_stateIds.compact();
    m_stateIds.begin();
  }

  // Call fn(layerId, nodeId, stateId) for each node
  template <typename Fn>
  void forEach(Fn&& fn) const
  {
    for (const auto& entry : m_stateIds)
      fn(static_cast<unsigned int>(entry.first >> 32), static_cast<unsigned int>(entry.first & 0xFFFFFFFF), entry.second);
  }

private:
  // Ordered as the layer and then the node
  static std::uint64_t keyOf(unsigned int layerId, unsigned int nodeId) noexcept { return std::uint64_t { layerId } << 32 | nodeId; }

  IdMap<unsigned int, std::uint64_t> m_stateIds;
};

} // namespace infomap

#endif // LAYER_NODES_H_
