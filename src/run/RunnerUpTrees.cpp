/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunnerUpTrees.h"
#include "RunResult.h"
#include "../search/LeafPartition.h"

#include <cmath>
#include <utility>

namespace infomap {

namespace {

  // The first trial wins a tie
  bool isBetter(double codelength, unsigned int trialIndex, const RunnerUpTrees::Candidate& than)
  {
    return codelength < than.codelength - minImprovement
        || (std::abs(codelength - than.codelength) < minImprovement && trialIndex < than.trialIndex);
  }

} // namespace

void RunnerUpTrees::add(const ColumnarTrial& trial, bool isBest, RunResult& result, const std::function<NodePaths()>& tree)
{
  if (trial.isDeep && isBetter(trial.codelength, trial.index, m_deepTree))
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
  if (!isBetter(codelengthIfDissolved, trialIndex, m_runnerUp))
    return false;
  m_runnerUp = { NodePaths(), codelengthIfDissolved, trialIndex };
  return codelengthIfDissolved < bestCodelength - minImprovement;
}

bool RunnerUpTrees::runnerUpPassesBest() const
{
  // What ColumnarSearch::codelengthIfDissolved() gives when it does not know
  constexpr double unknown = std::numeric_limits<double>::lowest();
  return m_bestIfDissolved > unknown && m_runnerUp.codelength > unknown && m_runnerUp.codelength < m_bestIfDissolved - minImprovement;
}

} // namespace infomap
