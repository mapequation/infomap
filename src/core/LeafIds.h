/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEAF_IDS_H_
#define LEAF_IDS_H_

#include <cstddef>
#include <vector>

namespace infomap {

/**
 * What the leaf nodes of a tree are called in the network, by their number in the tree.
 *
 * The search does not read this, so it is not in the nodes. Each kind of id has a list of its own,
 * which is empty as long as it would tell nothing new: state ids that are the numbers of the nodes,
 * physical ids that are the state ids, and a single layer.
 */
class LeafIds {
public:
  // Room for this many leaf nodes, in place of those before
  void reset(std::size_t capacity)
  {
    *this = {};
    m_capacity = capacity;
  }

  // The ids of the next leaf node
  void add(unsigned int stateId, unsigned int physicalId, unsigned int layerId)
  {
    append(m_stateIds, stateId, m_size, [](unsigned int leaf) { return leaf; });
    append(m_physicalIds, physicalId, stateId, [this](unsigned int leaf) { return this->stateId(leaf); });
    append(m_layerIds, layerId, 0, [](unsigned int) { return 0U; });
    ++m_size;
  }

  // The unique id of the state node, which is the number of the leaf node if it has not been given one
  unsigned int stateId(unsigned int leaf) const noexcept { return m_stateIds.empty() ? leaf : m_stateIds[leaf]; }

  // That of the physical node it is a state of, which on first-order networks is the node itself
  unsigned int physicalId(unsigned int leaf) const noexcept { return m_physicalIds.empty() ? stateId(leaf) : m_physicalIds[leaf]; }

  // The layer that it is in, on multilayer networks
  unsigned int layerId(unsigned int leaf) const noexcept { return m_layerIds.empty() ? 0 : m_layerIds[leaf]; }

private:
  // Start the list with what it left out at the first id that is not the expected one
  template <typename Function>
  void append(std::vector<unsigned int>& ids, unsigned int id, unsigned int expected, Function leftOut)
  {
    if (ids.empty() && id != expected) {
      ids.reserve(m_capacity);
      for (unsigned int leaf = 0; leaf < m_size; ++leaf)
        ids.push_back(leftOut(leaf));
      ids.push_back(id);
    } else if (!ids.empty()) {
      ids.push_back(id);
    }
  }

  std::vector<unsigned int> m_stateIds;
  std::vector<unsigned int> m_physicalIds;
  std::vector<unsigned int> m_layerIds;
  std::size_t m_capacity = 0;
  unsigned int m_size = 0;
};

} // namespace infomap

#endif // LEAF_IDS_H_
