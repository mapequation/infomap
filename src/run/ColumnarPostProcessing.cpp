/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarPostProcessing.h"
#include "RunResult.h"
#include "RunnerUpTrees.h"
#include "../config/Config.h"
#include "../output/PerLevelCodelength.h"
#include "../search/ColumnarSearch.h"
#include "../search/LeafPartition.h"
#include "../search/PartitionSearch.h"
#include "../utils/Log.h"
#include "../utils/TimingRegistry.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <sstream>
#include <utility>

namespace infomap {

namespace {

  // The path of a leaf node in a two-level tree is its module and its place in it
  bool isTwoLevel(const NodePaths& tree)
  {
    return std::all_of(tree.begin(), tree.end(), [](const NodePaths::value_type& nodePath) { return nodePath.second.size() == 2; });
  }

} // namespace

ColumnarPostProcessing::ColumnarPostProcessing(PartitionSearch& search, ColumnarSearch& columnar, RunnerUpTrees& trees, RunResult& result, TimingRegistry& timing)
    : m_search(search), m_config(search.getConfig()), m_columnar(columnar), m_trees(trees), m_result(result), m_timing(timing) {}

bool ColumnarPostProcessing::run(double oneLevelCodelength, unsigned long firstTrialSeed)
{
  const bool searchHasBestTrial = !m_result.bestTreeNeedsRestore && m_result.bestTrialIndex + 1 == m_result.numTrials();
  const bool isRescued = searchTwoLevelIfOneModule(oneLevelCodelength, firstTrialSeed);
  const bool isRepaired = repair();
  const bool isAsInTrials = !isRescued && !isRepaired;

  // The repair needs all leaf nodes at the same depth, so modules are dissolved after it. That can
  // change which trial is the best one. If it does, only the runner-up is dissolved.
  bool isDissolved = isAsInTrials && m_trees.runnerUpPassesBest() && dissolveRunnerUp();
  if (!isDissolved)
    isDissolved = dissolveBest(isAsInTrials && searchHasBestTrial);
  // The runner-up can still be better, if the best tree was repaired or its codelength was not known
  const auto& runnerUp = m_trees.runnerUp();
  if (runnerUp.trialIndex != m_result.bestTrialIndex && runnerUp.codelength < m_result.bestCodelength - minImprovement)
    isDissolved = dissolveRunnerUp() || isDissolved;

  m_trees.runnerUp().tree = NodePaths();
  m_trees.deepTree().tree = NodePaths();
  m_columnar.releaseStack();

  const bool isChanged = isDissolved || !isAsInTrials;
  if (isChanged)
    takeTree(isDissolved); // Dissolving leaves the tree in the search
  m_log.close(m_result.bestCodelength);
  return isChanged;
}

// Every trial can end in modules that are worse than one module. On networks of overlapping
// states a hierarchy grows from the wrong small modules, where the two-level search finds good ones.
// Not from a given partition, which is given back when nothing is better.
bool ColumnarPostProcessing::searchTwoLevelIfOneModule(double oneLevelCodelength, unsigned long firstTrialSeed)
{
  const double previous = m_result.bestCodelength;
  const bool isOneModule = oneLevelCodelength >= 0.0 && previous >= oneLevelCodelength - minImprovement;
  if (!isOneModule || m_config.twoLevel || !m_config.clusterDataFile.empty())
    return false;
  auto timer = m_timing.scope("flat_rescue_s");
  const double codelength = m_columnar.searchTwoLevel(firstTrialSeed, previous, m_result.bestTree);
  if (codelength >= previous - minImprovement)
    return false;
  m_result.bestCodelength = codelength;
  m_log.step("Flat rescue", fmt::format(FMT_STRING("every trial collapsed to one module; two-level search {} -> {}"), text::toPrecision(previous), text::toPrecision(codelength)));
  return true;
}

bool ColumnarPostProcessing::repair()
{
  const double previous = m_result.bestCodelength;
  auto timer = m_timing.scope("deep_repair_s");
  if (!repairTrees())
    return false;
  m_log.step("Deep repair", fmt::format(FMT_STRING("codelength {} -> {}"), text::toPrecision(previous), text::toPrecision(m_result.bestCodelength)));
  return true;
}

// The best tree, and the best one of more than two levels if the best tree has two
bool ColumnarPostProcessing::repairTrees()
{
  const bool triesDeepTree = m_config.twoLevel || isTwoLevel(m_result.bestTree);
  // The searches inside the modules take most of the time. A run with one trial makes them only if
  // that trial showed the sign of a network that needs it.
  const bool searchesInModules = m_config.numTrials > 1 || m_columnar.regroupEscalated();
  const bool isRepaired = m_columnar.repair(m_result.bestTree, m_result.bestCodelength, searchesInModules);

  auto& deep = m_trees.deepTree();
  if (!triesDeepTree || deep.tree.empty())
    return isRepaired;
  double codelength = deep.codelength;
  if (!m_columnar.repair(deep.tree, codelength, searchesInModules) || codelength >= m_result.bestCodelength - minImprovement)
    return isRepaired;
  m_result.bestTree = std::move(deep.tree);
  m_result.bestCodelength = codelength;
  m_result.bestTrialIndex = deep.trialIndex;
  return true;
}

bool ColumnarPostProcessing::dissolveBest(bool isInMemory)
{
  if (m_config.twoLevel || isTwoLevel(m_result.bestTree))
    return false;
  auto timer = m_timing.scope("dissolve_s");
  const double previous = m_result.bestCodelength;
  if (!m_columnar.dissolve(m_result.bestTree, m_result.bestCodelength, isInMemory))
    return false;
  m_log.step("Dissolve", fmt::format(FMT_STRING("unprofitable levels: codelength {} -> {}"), text::toPrecision(previous), text::toPrecision(m_result.bestCodelength)));
  return true;
}

// Without repairing it first
bool ColumnarPostProcessing::dissolveRunnerUp()
{
  auto& runnerUp = m_trees.runnerUp();
  if (runnerUp.tree.empty())
    return false;
  auto timer = m_timing.scope("dissolve_s");
  const double previous = m_result.bestCodelength;
  if (!m_columnar.dissolve(runnerUp.tree, m_result.bestCodelength, false))
    return false;
  m_result.bestTree = std::move(runnerUp.tree);
  runnerUp.tree.clear();
  m_result.bestTrialIndex = runnerUp.trialIndex;
  m_log.step("Dissolve", fmt::format(FMT_STRING("trial {}: codelength {} -> {}"), m_result.bestTrialIndex + 1, text::toPrecision(previous), text::toPrecision(m_result.bestCodelength)));
  return true;
}

// Give the best tree to the search, and tell the result about it
void ColumnarPostProcessing::takeTree(bool isInMemory)
{
  if (!isInMemory) {
    Log::ScopedMute mute;
    m_search.initTree(m_result.bestTree);
    m_columnar.scoreNodes();
  }
  m_search.setHierarchicalCodelength(m_result.bestCodelength);
  const auto levels = perLevelCodelength(m_search.root());
  std::ostringstream statistics;
  printPerLevelCodelength(levels, statistics);
  m_result.bestStatistics = statistics.str();
  m_result.bestNumLevels = static_cast<unsigned int>(levels.size());
  m_result.searchHasBestTree = true;
}

} // namespace infomap
