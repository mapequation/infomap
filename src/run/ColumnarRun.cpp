/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarRun.h"
#include "BestOfTrials.h"
#include "ColumnarPostProcessing.h"
#include "RunResult.h"
#include "../config/Config.h"
#include "../network/Network.h"
#include "../objective/BiasedMapEquation.h"
#include "../search/PartitionSearch.h"
#include "../utils/Console.h"

#include <algorithm>
#include <utility>

namespace infomap {

namespace {

  RunnerUpTrees treesToRemember(const Config& config, bool keepsGivenTree)
  {
    const bool keepsAny = !keepsGivenTree && !config.twoLevel && config.numTrials > 1;
    // No runner-up with the non-redundant map equation: what dissolving gives is known for the
    // standard one, and to score it is to make the tree
    return { keepsAny, keepsAny && !config.nonRedundant };
  }

} // namespace

ColumnarRun::ColumnarRun(PartitionSearch& search, std::shared_ptr<const ColumnarLevel> leafLevel, const Network& network, bool haveInitialPartition, TimingRegistry& timing)
    : m_search(search),
      m_config(search.getConfig()),
      m_timing(timing),
      m_input { std::move(leafLevel), BiasedMapEquation::entropyBiasTotalDegree(network) },
      m_mainSearch(search, m_input),
      // The run scores the given partition, or searches with its modules as they are. The stack of the
      // latter has other leaf nodes than the tree of the run.
      m_keepsGivenTree(m_config.noInfomap || (m_config.clusterDataIsHard && haveInitialPartition)),
      m_trees(treesToRemember(m_config, m_keepsGivenTree))
{
  Console::detail(1, "columnar native leaf input built from network ({} nodes)", network.numNodes());
}

bool ColumnarRun::isFlatFirst(unsigned int trialIndex) const { return (m_config.trialOffset + trialIndex) % 2 == 1; }

ColumnarTrial ColumnarRun::describe(unsigned int trialIndex, double codelength, unsigned int numLevels, const ColumnarSearch& search) const
{
  ColumnarTrial trial;
  trial.index = trialIndex;
  trial.codelength = codelength;
  trial.codelengthIfDissolved = m_trees.keepsRunnerUp() ? search.codelengthIfDissolved() : 0.0;
  trial.oneLevelCodelength = search.oneLevelCodelength();
  trial.isDeep = m_trees.keepsDeepTree() && numLevels >= 3;
  return trial;
}

void ColumnarRun::addTrial(const ColumnarTrial& trial, bool isBest, RunResult& result, const std::function<NodePaths()>& tree)
{
  m_oneLevelCodelength = std::max(m_oneLevelCodelength, trial.oneLevelCodelength);
  m_trees.add(trial, isBest, result, tree);
}

bool ColumnarRun::improveBest(RunResult& result, unsigned long firstTrialSeed)
{
  if (m_keepsGivenTree)
    return false;
  // A run with one trial has not listed its tree, which is the one in memory
  if (result.bestTree.empty())
    result.bestTree = leafPaths(m_search);
  if (result.bestTree.empty())
    return false;
  return ColumnarPostProcessing(m_search, m_mainSearch, m_trees, result, m_timing).run(m_oneLevelCodelength, firstTrialSeed);
}

} // namespace infomap
