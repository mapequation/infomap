/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarInput.h"
#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../PartitionSearch.h"
#include "../../config/Config.h"
#include "../../core/columnar/ColumnarLeafLevel.h"
#include "../../core/InfoNode.h"
#include "../../objective/columnar/EntropyBiasCorrection.h"
#include "../../objective/columnar/LossyCorrection.h"
#include "../../objective/columnar/MemCorrection.h"
#include "../../objective/columnar/MetaCorrection.h"
#include "../../objective/columnar/PreferredModulesCorrection.h"
#include "../PartitionTree.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  template <typename Function>
  auto valueOfEach(const std::vector<InfoNode*>& nodes, Function function) -> std::vector<decltype(function(*nodes.front()))>
  {
    std::vector<decltype(function(*nodes.front()))> values(nodes.size());
    std::transform(nodes.begin(), nodes.end(), values.begin(), [&](const InfoNode* node) { return function(*node); });
    return values;
  }

  // Any number of corrections can be combined, as each of them adds a term of its own. The tree
  // engine has a class for each objective, with only the terms of that class. It uses the meta data
  // alone when the network has state nodes too, for example. So the two engines score a partition
  // differently with some combinations of options.
  void addCorrections(ColumnarProblem& problem, const Config& config, const PartitionTree& tree, double entropyBiasSampleSize)
  {
    const std::vector<InfoNode*>& leafNodes = tree.leafNodes();
    const auto flowOf = [](const InfoNode& leaf) { return leaf.data.flow; };
    if (config.entropyBiasCorrection)
      problem.addCorrection(std::make_unique<EntropyBiasCorrection>(config.entropyBiasCorrectionMultiplier, entropyBiasSampleSize));
    if (config.preferredNumberOfModules != 0)
      problem.addCorrection(std::make_unique<PreferredModulesCorrection>(static_cast<int>(config.preferredNumberOfModules)));
    if (config.haveMetaData()) {
      // Only the first category of each node is used
      std::vector<int> category = valueOfEach(leafNodes, [&](const InfoNode& leaf) {
        const auto& metaData = tree.moduleTree().extras(leaf).metaData;
        return metaData.empty() ? 0 : metaData[0];
      });
      std::vector<double> weight = config.unweightedMetaData
          ? std::vector<double>(leafNodes.size(), 1.0 / static_cast<double>(leafNodes.size()))
          : valueOfEach(leafNodes, flowOf);
      problem.addCorrection(std::make_unique<MetaCorrection>(std::move(category), std::move(weight), config.metaDataRate));
    }
    if (config.haveMemory()) {
      std::vector<int> physicalNode = valueOfEach(leafNodes, [&](const InfoNode& leaf) { return static_cast<int>(tree.leafIds().physicalId(leaf.number)); });
      problem.addCorrection(std::make_unique<MemCorrection>(std::move(physicalNode), valueOfEach(leafNodes, flowOf)));
    }
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (config.lossy) {
      std::vector<double> entropy = valueOfEach(leafNodes, [](const InfoNode& leaf) { return leaf.objectiveData.lossyEntropy; });
      problem.addCorrection(std::make_unique<LossyCorrection>(valueOfEach(leafNodes, flowOf), std::move(entropy), config.lossyLambda));
    }
#endif
  }

} // namespace

ColumnarProblem makeColumnarProblem(PartitionSearch& search, const ColumnarInput& input, unsigned long seed)
{
  const Config& config = search.getConfig();
  const auto flowModelOf = [&](const ColumnarLevel& leaves) {
    return ColumnarBoundaryFlow::forLeaves(leaves, config.isUndirectedClustering(), config.recordsTeleportation());
  };
  const auto makeProblem = [&](ColumnarRunContext run) {
    if (!search.tree().haveHardPartition())
      return ColumnarProblem::withBorrowedLeaves(*input.leaves, flowModelOf(*input.leaves), seed, std::move(run));
    // The leaf nodes are the modules that are kept together
    ColumnarLevel leaves = makeColumnarLeafLevel(search.tree().moduleTree());
    const ColumnarBoundaryFlow flow = flowModelOf(leaves);
    return ColumnarProblem(std::move(leaves), flow, seed, std::move(run));
  };
  ColumnarProblem problem = makeProblem({ [&search] { search.pollInterrupt(); }, config.innerParallelization, [&search](unsigned int threads) { search.recordTeamSize(threads); } });
  addCorrections(problem, config, search.tree(), input.entropyBiasSampleSize);
  return problem;
}

} // namespace infomap
