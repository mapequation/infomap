/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULE_RENEWAL_H_
#define MODULE_RENEWAL_H_

#include "GroupHierarchy.h"
#include "GroupMover.h"

#include <cstdint>
#include <unordered_set>
#include <vector>

namespace infomap {

/**
 * Searches for new modules of the units of each level, within the module two levels up that has them, and
 * keeps them where they give a shorter codelength.
 *
 * It remembers the modules that it has searched, by a hash of the nodes in them and how they are divided,
 * so that a later round only searches where something has changed since.
 */
class ModuleRenewal {
public:
  // For the units of all levels from this one and up, but not for the top modules
  void renew(GroupHierarchy& hierarchy, int fromLevel, SearchState& state);

private:
  using Hashes = IdVector<std::uint64_t>;

  void renewLevel(GroupHierarchy& hierarchy, int k, const Hashes& hashOfUnit, SearchState& state);

  std::vector<std::unordered_set<std::uint64_t>> m_searched; // On each level
};

/**
 * Move units to modules, then those modules as units, and so on until that gives no more.
 * @param maxPasses 1 only moves the units themselves
 * @param firstPasses if given, gets the modules after the second and third pass, where there are more
 */
UnitModules findModules(const FlowGraph& graph, const MoveOptions& options, SearchState& state, int maxPasses = 100, std::vector<UnitModules>* firstPasses = nullptr);

} // namespace infomap

#endif // MODULE_RENEWAL_H_
