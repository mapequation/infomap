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
#include "../../objective/RegularizedMemoryMapEquation.h"
#include "../../objective/RegularizedMultilayerMapEquation.h"

#include <memory>
#include <utility>

namespace infomap {

namespace {
  template <typename Objective>
  std::unique_ptr<Optimizer> makeOptimizerFor(PartitionSearch& search, const Config& objectiveConfig)
  {
    auto objective = std::make_unique<Objective>();
    objective->checkSupported(objectiveConfig);
    objective->init(objectiveConfig);
    auto optimizer = std::make_unique<OptimizerFor<Objective>>(search, *objective);
    search.tree().setObjective(std::move(objective));
    return optimizer;
  }
} // namespace

std::unique_ptr<Optimizer> makeOptimizer(PartitionSearch& search, const Config& objectiveConfig)
{
  // An objective that an option asks for goes before one that the input leads to. It is then the one
  // that is asked if it supports the input, and refuses it if not.
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (objectiveConfig.lossy)
    return makeOptimizerFor<LossyMapEquation>(search, objectiveConfig);
#endif
  if (objectiveConfig.usesBipartiteMapEquation())
    return makeOptimizerFor<BipartiteMapEquation>(search, objectiveConfig);
#if INFOMAP_FEATURE_METADATA_ENCODING
  // The meta data is in the coded flow, which the run searches, and not in a term of the objective
  if (objectiveConfig.metaDataEncoding)
    return makeOptimizerFor<BiasedMapEquation>(search, objectiveConfig);
#endif
  if (objectiveConfig.haveMetaData())
    return makeOptimizerFor<MetaMapEquation>(search, objectiveConfig);
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  if (objectiveConfig.haveMemory() && objectiveConfig.isRegularizedMultilayerFlow())
    return makeOptimizerFor<RegularizedMultilayerMemMapEquation>(search, objectiveConfig);
  if (objectiveConfig.isRegularizedMemoryFlow())
    return makeOptimizerFor<RegularizedMemoryMemMapEquation>(search, objectiveConfig);
#endif
  if (objectiveConfig.haveMemory())
    return makeOptimizerFor<MemMapEquation>(search, objectiveConfig);
  return makeOptimizerFor<BiasedMapEquation>(search, objectiveConfig);
}

std::unique_ptr<Optimizer> makeSuperOptimizer(PartitionSearch& search, const Config& config)
{
  Config objectiveConfig;
  // To enter a module by teleportation is coded as to enter it by a link
  objectiveConfig.recordedTeleportation = config.recordedTeleportation;
  objectiveConfig.bipartite = config.bipartite;
  objectiveConfig.bipartiteMapEquation = config.bipartiteMapEquation;
  objectiveConfig.nodeTypeFlippingRate = config.nodeTypeFlippingRate;
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  // The modules keep how much they teleport in each layer, which is not in their flow
  if (config.isRegularizedMultilayerFlow())
    return makeOptimizerFor<RegularizedMultilayerSuperMapEquation>(search, objectiveConfig);
  if (config.isRegularizedMemoryFlow())
    return makeOptimizerFor<RegularizedMemorySuperMapEquation>(search, objectiveConfig);
#endif
  return makeOptimizer(search, objectiveConfig);
}

} // namespace infomap
