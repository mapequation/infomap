/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Optimizer.h"
#include "OptimizerFor.h"
#include "OptimizerStart.h"
#include "OptimizerSweep.h"
#include "OptimizerParallelSweep.h"
#include "OptimizerConsolidation.h"
#include "../../objective/BiasedMapEquation.h"
#include "../../objective/BipartiteMapEquation.h"
#include "../../objective/LossyMapEquation.h"
#include "../../objective/MemMapEquation.h"
#include "../../objective/MetaMapEquation.h"
#include "../../objective/RegularizedMultilayerMapEquation.h"

#include <memory>
#include <utility>

namespace infomap {

namespace {
  template <typename Objective>
  std::unique_ptr<Optimizer> makeOptimizerFor(PartitionSearch& search, const Config& objectiveConfig)
  {
    auto objective = std::make_unique<Objective>();
    objective->init(objectiveConfig);
    auto optimizer = std::make_unique<OptimizerFor<Objective>>(search, *objective);
    search.tree().setObjective(std::move(objective));
    return optimizer;
  }
} // namespace

std::unique_ptr<Optimizer> makeOptimizer(PartitionSearch& search, const Config& objectiveConfig)
{
  if (objectiveConfig.haveMetaData())
    return makeOptimizerFor<MetaMapEquation>(search, objectiveConfig);
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  if (objectiveConfig.haveMemory() && objectiveConfig.isRegularizedMultilayerFlow())
    return makeOptimizerFor<RegularizedMultilayerMapEquation>(search, objectiveConfig);
#endif
  if (objectiveConfig.haveMemory())
    return makeOptimizerFor<MemMapEquation>(search, objectiveConfig);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (objectiveConfig.lossy)
    return makeOptimizerFor<LossyMapEquation>(search, objectiveConfig);
#endif
  if (objectiveConfig.usesBipartiteMapEquation())
    return makeOptimizerFor<BipartiteMapEquation>(search, objectiveConfig);
  return makeOptimizerFor<BiasedMapEquation>(search, objectiveConfig);
}

} // namespace infomap
