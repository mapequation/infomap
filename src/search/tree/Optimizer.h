/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPTIMIZER_H_
#define OPTIMIZER_H_

#include "../../core/FlowData.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace infomap {

struct Config;
class PartitionSearch;

// How the optimizer is to sweep over the nodes, which depends on where the search is
struct SweepRules {
  // At most this many sweeps, or 0 for as many as shorten the code
  unsigned int maxSweeps = 0;
  // Whether a node that others have joined stays where it is, in the first sweep or in all. When
  // the nodes start alone, modules then grow around those visited first instead of breaking up.
  bool joinedNodesStayAtFirst = false;
  bool joinedNodesAlwaysStay = false;
  // Lossy map equation: whether to try to start a noise module when the sweeps are done
  bool mayStartNoiseModule = false;
};

// What becomes of the active nodes that are modules when consolidateModules() makes new ones
enum class OldModules : std::uint8_t {
  Keep, // As children of the new ones
  Replace, // Their children go to the new ones
};

/**
 * Moves the nodes of the active network of a search between modules, to shorten the code.
 *
 * It holds the flow and the number of nodes of each module. A module is only
 * an index of the nodes until consolidateModules() makes a tree node of it.
 */
class Optimizer {
public:
  Optimizer() = default;
  virtual ~Optimizer() = default;
  Optimizer(const Optimizer&) = delete;
  Optimizer& operator=(const Optimizer&) = delete;

  // ----------------------------------- Start -----------------------------------

  // Put each active node in a module of its own
  virtual void initPartition() = 0;

  // Start from the given modules of the active nodes instead. The flow of the modules saves
  // a pass over the links, and is empty if it is not known.
  virtual void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow) = 0;

  // Free the data of the modules and the scratch space of the sweeps. The codelength stays.
  // initPartition() is needed before the next move.
  virtual void releaseSearchBuffers() = 0;

  virtual unsigned int numActiveModules() const = 0;

  // ----------------------------------- Move ------------------------------------

  // Let the next sweep visit only these nodes of the active network. All are visited after
  // initPartition(), and the neighbours of a node that moves are visited again as always.
  virtual void setNodesToVisit(const std::vector<bool>& toVisit) = 0;

  // Whether each node of the active network is left to visit after the last sweep
  virtual std::vector<bool> nodesToVisit() const = 0;

  // Move each node to the module that shortens the code the most, sweep after sweep. Returns the
  // number of sweeps that shortened it.
  virtual unsigned int optimizeActiveNetwork(const SweepRules& rules) = 0;

  virtual void moveActiveNodesToPredefinedModules(const std::vector<unsigned int>& modules) = 0;

  // Right after initPartition(): put the active nodes of each group in one module, group by
  // group, and keep each merge that shortens the code. With `maxCodebookIncrease`, a merge
  // must also add less than its group's entry to the codelength outside the index codebook.
  // Returns the number of groups merged.
  virtual unsigned int mergeActiveNodeGroups(const std::vector<unsigned int>& groups, const std::vector<double>* maxCodebookIncrease) = 0;

  // ------------------------------------ End ------------------------------------

  // Make a tree node of each module, with the active nodes as children, or with their children if
  // the active nodes are modules and are to be replaced
  virtual void consolidateModules(OldModules oldModules) = 0;

  // Whether the moves since the modules were last consolidated have shortened the code
  virtual bool hasImprovedSinceConsolidated() const = 0;
  // Go back to the codelength of the modules last consolidated
  virtual void restoreConsolidatedCodelength() = 0;
};

// Give the tree of the search the objective that the settings ask for, and make the optimizer for
// it. The settings can differ from those of the search, which has to outlive the optimizer.
std::unique_ptr<Optimizer> makeOptimizer(PartitionSearch& search, const Config& objectiveConfig);

// The one for a search whose nodes are modules, with the codelength of the index codebooks above them
std::unique_ptr<Optimizer> makeSuperOptimizer(PartitionSearch& search, const Config& config);

} // namespace infomap

#endif // OPTIMIZER_H_
