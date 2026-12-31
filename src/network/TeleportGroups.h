/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef TELEPORT_GROUPS_H_
#define TELEPORT_GROUPS_H_

#include "../utils/Range.h"

#include <vector>

namespace infomap {

/**
 * Teleportation that lands on different nodes depending on where it starts, as sums of a source term
 * times a target weight: in each group, the flow that its nodes send away lands on its nodes by their
 * weight. A node can be in several groups, and a weight can be negative, where one group takes back
 * what another gives. The number of entries is what the memory and the time of the search follow.
 */
struct TeleportGroups {
  struct Entry {
    unsigned int group;
    double flow; // that the node sends in the group
    double weight; // of the node as a target there
  };

  bool empty() const noexcept { return entries.empty(); }
  // The entries of a node, given by its index in the network
  Range<const Entry*> of(unsigned int node) const { return rowOf(entries, start, node); }

  std::vector<unsigned int> start; // size numNodes + 1
  std::vector<Entry> entries;
};

} // namespace infomap

#endif // TELEPORT_GROUPS_H_
