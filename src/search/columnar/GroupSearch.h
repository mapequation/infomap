/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef GROUP_SEARCH_H_
#define GROUP_SEARCH_H_

#include "FlowGraph.h"
#include "../../core/IdVector.h"

#include <functional>
#include <vector>

namespace infomap {

struct GroupSearchOptions {
  bool twoLevel = false;
  unsigned long seed = 0;
  std::function<void()> pollInterrupt; // Throws if the run is to stop
};

/**
 * The modules that a search finds.
 */
struct ModuleHierarchy {
  // The module on level k + 1 of each unit of level k, from the nodes to those in the top modules. Each
  // module has units.
  std::vector<IdVector<int>> moduleOf;
  double codelength = 0.0;
};

/**
 * Search for the modules at all levels that make the codelength of the standard map equation the
 * shortest, also for a network with state nodes.
 *
 * A few sweeps over the nodes give small groups of them, and most of the search works on those groups
 * instead of on the nodes. It finds modules without levels between them, and then levels above and
 * below those. The nodes come back at the end, when units of all levels move to any module in the
 * hierarchy, and the modules in each module are searched for anew.
 */
ModuleHierarchy searchGroups(FlowGraph nodes, const GroupSearchOptions& options);

} // namespace infomap

#endif // GROUP_SEARCH_H_
