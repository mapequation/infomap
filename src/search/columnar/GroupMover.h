/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef GROUP_MOVER_H_
#define GROUP_MOVER_H_

#include "FlowGraph.h"

#include <cstddef>
#include <functional>
#include <limits>
#include <random>

namespace infomap {

// What all parts of a search share
struct SearchState {
  std::mt19937_64 random;
  std::function<void()> pollInterrupt; // Throws if the run is to stop

  std::size_t randomIndex(std::size_t size) { return static_cast<std::size_t>(random() % size); }
};

// The modules above those that units move between, which the units stay in
struct ParentModules {
  const IdVector<int>* parentOf = nullptr; // Of each unit. Null if all units are in the root.
  const IdVector<double>* exit = nullptr; // The exit flow of each parent. Null for the root, which has none.
  int numParents = 1;
};

struct MoveOptions {
  UnitKind kind = UnitKind::nodes;
  // Whether a module with a single module in it has no codelength, as it is left out of the tree that
  // is made of the levels. A module with a single node in it is kept, and is not free.
  bool singlesAreFree = false;
  ParentModules parents;
  int maxSweeps = std::numeric_limits<int>::max();
  double minGainOfSweep = 1e-10; // What a sweep has to gain for there to be another one
};

/**
 * Move each unit to the module where the codelength gets the shortest, until that gives no more.
 *
 * @param modules The modules to start from. The ones that are left are numbered from 0, in the order
 * of their first units.
 * @return how much shorter the codelength gets
 */
double moveUnits(const FlowGraph& graph, UnitModules& modules, const MoveOptions& options, SearchState& state);

// Each unit in a module of its own
UnitModules singleModules(int numUnits);

} // namespace infomap

#endif // GROUP_MOVER_H_
