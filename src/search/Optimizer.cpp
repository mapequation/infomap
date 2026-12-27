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
#include "../core/BiasedMapEquation.h"
#include "../core/LossyMapEquation.h"
#include "../core/MemMapEquation.h"
#include "../core/MetaMapEquation.h"
#include "../core/RegularizedMultilayerMapEquation.h"

namespace infomap {

std::unique_ptr<Optimizer> makeOptimizer(PartitionSearch& search, const Config& objectiveConfig)
{
  if (objectiveConfig.haveMetaData())
    return std::make_unique<OptimizerFor<MetaMapEquation>>(search, objectiveConfig);
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  if (objectiveConfig.haveMemory() && objectiveConfig.isRegularizedMultilayerFlow())
    return std::make_unique<OptimizerFor<RegularizedMultilayerMapEquation>>(search, objectiveConfig);
#endif
  if (objectiveConfig.haveMemory())
    return std::make_unique<OptimizerFor<MemMapEquation>>(search, objectiveConfig);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (objectiveConfig.lossy)
    return std::make_unique<OptimizerFor<LossyMapEquation>>(search, objectiveConfig);
#endif
  return std::make_unique<OptimizerFor<BiasedMapEquation>>(search, objectiveConfig);
}

} // namespace infomap
