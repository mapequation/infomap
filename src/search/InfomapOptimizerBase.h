/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_OPTIMIZER_BASE_H_
#define INFOMAP_OPTIMIZER_BASE_H_

#include "../io/Config.h"
#include "../core/InfoNode.h"
#include "../core/MapEquationBase.h"
#include "../core/FlowData.h"
#include <vector>

namespace infomap {

class PartitionSearch;

class InfomapOptimizerBase {
  friend class PartitionSearch;

public:
  InfomapOptimizerBase() = default;

  virtual ~InfomapOptimizerBase() = default;

  virtual void init(PartitionSearch* search, const Config& objectiveConfig) = 0;

  virtual MapEquationBase& objective() = 0;
  virtual const MapEquationBase& objective() const = 0;

protected:
  virtual unsigned int numActiveModules() const = 0;

  // ===================================================
  // Run: Partition: *
  // ===================================================

  virtual void initPartition() = 0;

  //! Free the per-module data and the scratch space of the move loop. The codelength stays;
  //! initPartition() is needed before the next move.
  virtual void releaseSearchBuffers() = 0;

  // Let the next sweep visit only these nodes of the active network. All are visited after
  // initPartition(), and the neighbours of a node that moves are visited again as always.
  virtual void setNodesToVisit(const std::vector<bool>& toVisit) = 0;

  // Whether each node of the active network is left to visit after the last sweep
  virtual std::vector<bool> nodesToVisit() const = 0;

  virtual void moveActiveNodesToPredefinedModules(const std::vector<unsigned int>& modules) = 0;

  // Start from the given modules of the active nodes instead of one module for each node. If the
  // flow of the modules is known, it saves a pass over the links.
  virtual void initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow = {}) = 0;

  // Right after initPartition(): put the active nodes of each group in one module, group by
  // group, and keep each merge that shortens the code. With `maxCodebookIncrease`, a merge
  // must also add less than its group's entry to the codelength outside the index codebook.
  // Returns the number of groups merged.
  virtual unsigned int mergeActiveNodeGroups(const std::vector<unsigned int>& groups, const std::vector<double>* maxCodebookIncrease) = 0;

  virtual unsigned int optimizeActiveNetwork() = 0;

  virtual unsigned int tryMoveEachNodeIntoBestModule() = 0;

  // virtual unsigned int tryMoveEachNodeIntoBestModuleLocal() = 0;

  virtual unsigned int tryMoveEachNodeIntoBestModuleInParallel() = 0;

  virtual void consolidateModules(bool replaceExistingModules = true) = 0;

  virtual bool restoreConsolidatedOptimizationPointIfNoImprovement(bool forceRestore = false) = 0;
};

} /* namespace infomap */

#endif // INFOMAP_OPTIMIZER_BASE_H_
