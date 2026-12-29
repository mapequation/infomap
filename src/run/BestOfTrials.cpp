/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "BestOfTrials.h"
#include "ColumnarRun.h"
#include "RunResult.h"
#include "../core/iterators/InfomapIterator.h"
#include "../search/PartitionTree.h"

#include <sstream>
#include <utility>

namespace infomap {

bool BestOfTrials::mayNeedTree(const FinishedTrial& trial) const
{
  return trial.codelength < m_bestCodelength.load(std::memory_order_relaxed) + codelengthTolerance
      || (m_columnar != nullptr && m_columnar->mayKeepTree(trial.columnar));
}

bool BestOfTrials::add(const FinishedTrial& trial, PartitionTree& partition, NodePaths tree)
{
  const std::lock_guard<std::mutex> lock(m_mutex);
  const bool isBest = isBetterTrial(trial.codelength, trial.index, m_result.bestCodelength, m_result.bestTrialIndex);
  if (m_columnar != nullptr)
    m_columnar->addTrial(trial.columnar, isBest, m_result, [&] { return tree.empty() ? leafPaths(partition) : tree; });
  if (!isBest)
    return false;

  std::ostringstream statistics;
  printPerLevelCodelength(trial.levels, statistics);
  m_result.bestStatistics = statistics.str();
  m_result.bestNumLevels = static_cast<unsigned int>(trial.levels.size());
  m_result.bestCodelength = trial.codelength;
  m_result.bestTrialIndex = trial.index;
  if (m_listsTree) {
    m_result.bestTree = NodePaths(); // Not both at the same time, as they take much memory
    m_result.bestTree = tree.empty() ? leafPaths(partition) : std::move(tree);
  }
  m_bestCodelength.store(trial.codelength, std::memory_order_relaxed);
  return true;
}

NodePaths leafPaths(PartitionTree& partition)
{
  NodePaths paths;
  paths.reserve(partition.numLeafNodes());
  for (InfomapLeafIterator it(&partition.root(), 1); !it.isEnd(); ++it)
    paths.emplace_back(it->stateId, it.path());
  return paths;
}

} // namespace infomap
