/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunnerUpTrees.h"
#include "RunResult.h"

#include <utility>

namespace infomap {

void RunnerUpTrees::add(const ColumnarTrial& trial, bool isBest, RunResult& result, const std::function<NodePaths()>& tree)
{
  if (trial.isDeep && isBetterTrial(trial.codelength, trial.index, m_deepTree.codelength, m_deepTree.trialIndex))
    m_deepTree = { tree(), trial.codelength, trial.index };

  if (!m_keepsRunnerUp)
    return;
  if (isBest) {
    // What was the best trial can be the runner-up now
    const bool haveBest = result.bestCodelength < std::numeric_limits<double>::max();
    if (haveBest && claimRunnerUp(result.bestTrialIndex, m_bestIfDissolved, trial.codelength))
      m_runnerUp.tree = std::move(result.bestTree);
    m_bestIfDissolved = trial.codelengthIfDissolved;
  } else if (claimRunnerUp(trial.index, trial.codelengthIfDissolved, result.bestCodelength)) {
    m_runnerUp.tree = tree();
  }
}

// Make a trial the runner-up if it is better than that one. Returns whether its tree is needed. It is
// not if it cannot get shorter than the best one, whose codelength only falls.
bool RunnerUpTrees::claimRunnerUp(unsigned int trialIndex, double codelengthIfDissolved, double bestCodelength)
{
  if (!isBetterTrial(codelengthIfDissolved, trialIndex, m_runnerUp.codelength, m_runnerUp.trialIndex))
    return false;
  m_runnerUp = { NodePaths(), codelengthIfDissolved, trialIndex };
  return codelengthIfDissolved < bestCodelength - codelengthTolerance;
}

bool RunnerUpTrees::runnerUpPassesBest() const
{
  // What ColumnarSearch::codelengthIfDissolved() gives when it does not know
  constexpr double unknown = std::numeric_limits<double>::lowest();
  return m_bestIfDissolved > unknown && m_runnerUp.codelength > unknown && m_runnerUp.codelength < m_bestIfDissolved - codelengthTolerance;
}

} // namespace infomap
