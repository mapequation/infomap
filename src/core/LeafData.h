/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEAF_DATA_H_
#define LEAF_DATA_H_

#include "FlowData.h"
#include "InfoNode.h"
#include "LeafIds.h"
#include "../network/MemoryTeleportation.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

/**
 * What is known of the leaf nodes of a tree that is not in the nodes themselves, by their number.
 *
 * The search visits the leaf nodes in random order, so a node has only what most visits read, and
 * the rest is in lists here. A list is empty, and takes no memory, on the networks that have no use
 * for it. ModuleTree has the same for its modules in the nodes, and answers for both kinds.
 *
 * Trees of the same network share what does not change: see shareNetworkData().
 */
class LeafData {
public:
  // ----------------- From the network, and shared between its trees -----------------

  const LeafIds& ids() const noexcept
  {
    static const LeafIds none;
    return m_ids == nullptr ? none : *m_ids;
  }
  void setIds(LeafIds ids) { m_ids = std::make_shared<const LeafIds>(std::move(ids)); }

  // The recorded teleportation, which is zero until it is set
  TeleportFlow teleportFlow(unsigned int leaf) const noexcept { return m_teleportFlow == nullptr ? TeleportFlow() : (*m_teleportFlow)[leaf]; }
  void setTeleportFlow(std::vector<TeleportFlow> flow) { m_teleportFlow = std::make_shared<const std::vector<TeleportFlow>>(std::move(flow)); }

  // The teleportation that lands by what the states remember, or null. The states are given for the
  // leaf nodes of a tree of a part of the network, or are else the leaf nodes themselves.
  const std::shared_ptr<const MemoryTeleportation>& memoryTeleportation() const noexcept { return m_memoryTeleportation; }
  void setMemoryTeleportation(std::shared_ptr<const MemoryTeleportation> teleportation) noexcept { m_memoryTeleportation = std::move(teleportation); }
  unsigned int stateOf(unsigned int leaf) const noexcept { return m_states.empty() ? leaf : m_states[leaf]; }
  void setStates(std::vector<unsigned int> states) noexcept { m_states = std::move(states); }

  // Read all of that from the lists of another tree of the same network. They stay as long as a
  // tree reads them.
  void shareNetworkData(const LeafData& other) noexcept
  {
    m_ids = other.m_ids;
    m_teleportFlow = other.m_teleportFlow;
    m_memoryTeleportation = other.m_memoryTeleportation;
  }

  // ------------------------------- From the objective -------------------------------

  // Here and not in the objective, as the search copies that to be able to go back

  // What the objective keeps of a leaf node besides its flow, on the few networks where it does
  const ObjectiveExtras& extras(unsigned int leaf) const noexcept { return leaf < m_extras.size() ? m_extras[leaf] : ObjectiveExtras::none(); }

  // The same to write to, with room for that many leaf nodes made at once. Another call can move it.
  ObjectiveExtras& ensureExtras(unsigned int leaf, std::size_t numLeafNodes)
  {
    if (leaf >= m_extras.size())
      m_extras.resize(std::max<std::size_t>(numLeafNodes, std::size_t { leaf } + 1));
    return m_extras[leaf];
  }

  // On networks with state nodes: the physical node of each leaf node, numbered from zero
  const std::vector<unsigned int>& physicalNodes() const noexcept { return m_physicalNodes; }
  void setPhysicalNodes(std::vector<unsigned int> physicalNodes) noexcept { m_physicalNodes = std::move(physicalNodes); }

private:
  std::shared_ptr<const LeafIds> m_ids; // Null if there are none
  std::shared_ptr<const std::vector<TeleportFlow>> m_teleportFlow; // Null if there is none
  std::shared_ptr<const MemoryTeleportation> m_memoryTeleportation;
  std::vector<unsigned int> m_states;
  std::vector<ObjectiveExtras> m_extras;
  std::vector<unsigned int> m_physicalNodes;
};

} // namespace infomap

#endif // LEAF_DATA_H_
