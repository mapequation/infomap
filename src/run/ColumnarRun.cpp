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
#include "../core/ColumnarLeafLevel.h"
#include "../network/Network.h"
#include "../objective/OptionalTerms.h"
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

ColumnarRun::ColumnarRun(PartitionSearch& search, const Network& network, const NetworkFlow& flow, bool haveInitialPartition, TimingRegistry& timing)
    : m_search(search),
      m_config(search.getConfig()),
      m_timing(timing),
      m_input { std::make_shared<const ColumnarLevel>(makeColumnarLeafLevel(network, flow, m_config)), entropyBiasSampleSize(network, m_config.isUndirectedClustering()) },
      m_mainSearch(*this, search),
      // The run scores the given partition, or searches with its modules as they are. The stack of the
      // latter has other leaf nodes than the tree of the run.
      m_keepsGivenTree(m_config.noInfomap || (m_config.clusterDataIsHard && haveInitialPartition)),
      m_trees(treesToRemember(m_config, m_keepsGivenTree))
{
  Console::detail(1, "columnar leaf level built from network ({} nodes)", network.numNodes());
}

bool ColumnarRun::improveBest(RunResult& result, unsigned long firstTrialSeed)
{
  if (m_keepsGivenTree)
    return false;
  // A run with one trial has not listed its tree, which is the one in memory
  if (result.bestTree.empty())
    result.bestTree = leafPaths(m_search.tree());
  if (result.bestTree.empty())
    return false;
  return ColumnarPostProcessing(m_search, m_mainSearch.columnar(), m_trees, result, m_timing).run(m_oneLevelCodelength, firstTrialSeed);
}

// ===================================================
// The trials
// ===================================================

ColumnarRun::ColumnarTrialSearch::ColumnarTrialSearch(ColumnarRun& run, PartitionSearch& search)
    : m_run(run), m_search(search), m_columnar(search, run.m_input) {}

void ColumnarRun::ColumnarTrialSearch::run(unsigned int trialIndex)
{
  // Every other trial, by the index in the whole run, so that it is the same ones when a run is split up
  const bool isFlatFirst = (m_run.m_config.trialOffset + trialIndex) % 2 == 1;
  m_columnar.run(isFlatFirst);
}

void ColumnarRun::ColumnarTrialSearch::scoreRestoredTree(double codelength)
{
  m_columnar.scoreNodes();
  m_search.tree().setHierarchicalCodelength(codelength);
}

void ColumnarRun::ColumnarTrialSearch::describeTrial(const FinishedTrial& trial)
{
  m_trial.index = trial.index;
  m_trial.codelength = trial.codelength;
  m_trial.codelengthIfDissolved = m_run.m_trees.keepsRunnerUp() ? m_columnar.codelengthIfDissolved() : 0.0;
  m_trial.oneLevelCodelength = m_columnar.oneLevelCodelength();
  m_trial.isDeep = m_run.m_trees.keepsDeepTree() && trial.levels.size() >= 3;
}

void ColumnarRun::ColumnarTrialSearch::rememberTrial(bool isBest, RunResult& result, const std::function<NodePaths()>& tree)
{
  m_run.m_oneLevelCodelength = std::max(m_run.m_oneLevelCodelength, m_trial.oneLevelCodelength);
  m_run.m_trees.add(m_trial, isBest, result, tree);
}

} // namespace infomap
