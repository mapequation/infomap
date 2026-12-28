/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarRun.h"
#include "RunSession.h"
#include "../columnar/ColumnarHierarchy.h"
#include "../columnar/ColumnarLeafLevel.h"
#include "../config/Config.h"
#include "../network/Network.h"
#include "../objective/BiasedMapEquation.h"
#include "../output/PerLevelCodelength.h"
#include "../search/PartitionSearch.h"
#include "../utils/Console.h"
#include "../utils/Date.h"
#include "../utils/Log.h"
#include "../utils/Stopwatch.h"
#include "../utils/TimingRegistry.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <utility>

namespace infomap {

namespace {

  constexpr double tolerance = 1e-10;

  // The path of a leaf node in a two-level tree is its module and its place in it
  bool isTwoLevel(const NodePaths& tree)
  {
    return !tree.empty() && std::all_of(tree.begin(), tree.end(), [](const NodePaths::value_type& nodePath) { return nodePath.second.size() == 2; });
  }

  // The part of the log for what is done after the trials. It opens with the first step that
  // changes the tree, or at once with -v, as the time is worth a line then.
  class PostProcessingLog {
  public:
    PostProcessingLog()
    {
      if (Log(1).isVisible())
        open();
    }

    template <typename... Args>
    void status(const char* label, Args&&... args)
    {
      open();
      Console().status(label, fmt::format(std::forward<Args>(args)...));
    }

    void close(double codelength)
    {
      if (!m_isOpen)
        return;
      Console console;
      Log() << "\n"
            << console.green() << "Done" << console.reset()
            << " post-processing in " << m_timer.getElapsedTimeInSec() << "s"
            << " | codelength " << text::toPrecision(codelength) << "\n";
    }

  private:
    void open()
    {
      if (m_isOpen)
        return;
      m_isOpen = true;
      Console console;
      Log() << "\n"
            << console.cyan() << "Post-processing" << console.reset()
            << console.dim() << " started " << m_startDate << console.reset() << "\n";
    }

    const Date m_startDate;
    Stopwatch m_timer { true };
    bool m_isOpen = false;
  };

} // namespace

ColumnarRun::ColumnarRun(PartitionSearch& search, const Network& network, bool haveInitialPartition, TimingRegistry& timing)
    : m_search(search),
      m_config(search.getConfig()),
      m_timing(timing),
      m_input { makeColumnarLeafLevel(network, m_config), BiasedMapEquation::entropyBiasTotalDegree(network) },
      m_mainSearch(search, m_input),
      // Scoring the given partition, or searching with its modules as they are. The stack of the
      // latter has other leaf nodes than the tree of the run.
      m_keepsGivenTree(m_config.noInfomap || (m_config.clusterDataIsHard && haveInitialPartition)),
      m_tracksDeepTree(!m_keepsGivenTree && !m_config.twoLevel && m_config.numTrials > 1 && ColumnarHierarchy::hierarchicalWinnerRepairEnabled()),
      // Not with the non-redundant code: the gain of dissolving is one of the base map equation
      // there, and to score it is to make the tree
      m_tracksRunnerUp(!m_keepsGivenTree && !m_config.twoLevel && m_config.numTrials > 1 && !m_config.nonRedundant)
{
  Console::detail(1, "columnar native leaf input built from network ({} nodes)", network.numNodes());
}

bool ColumnarRun::isFlatFirst(unsigned int trialIndex) const { return (m_config.trialOffset + trialIndex) % 2 == 1; }

// ===================================================
// The trials
// ===================================================

bool ColumnarRun::Candidate::isWorseThan(double otherCodelength, unsigned int otherTrialIndex) const
{
  return otherCodelength < codelength - tolerance
      || (std::abs(otherCodelength - codelength) < tolerance && otherTrialIndex < trialIndex);
}

ColumnarRun::Trial ColumnarRun::describe(unsigned int trialIndex, double codelength, unsigned int numLevels, const ColumnarSearch& search) const
{
  Trial trial;
  trial.index = trialIndex;
  trial.codelength = codelength;
  trial.codelengthIfDissolved = m_tracksRunnerUp ? search.codelengthIfDissolved() : 0.0;
  trial.oneLevelCodelength = search.oneLevelCodelength();
  trial.isDeep = m_tracksDeepTree && numLevels >= 3;
  return trial;
}

void ColumnarRun::addTrial(const Trial& trial, bool isBest, RunResult& result, const std::function<NodePaths()>& tree)
{
  m_oneLevelCodelength = std::max(m_oneLevelCodelength, trial.oneLevelCodelength);

  if (trial.isDeep && m_bestDeep.isWorseThan(trial.codelength, trial.index))
    m_bestDeep = { tree(), trial.codelength, trial.index };

  if (!m_tracksRunnerUp)
    return;
  if (isBest) {
    // The best trial until now is a runner-up now
    const bool haveBest = result.bestCodelength < std::numeric_limits<double>::max();
    if (haveBest && claimRunnerUp(result.bestTrialIndex, m_bestIfDissolved, trial.codelength))
      m_runnerUp.tree = std::move(result.bestTree);
    m_bestIfDissolved = trial.codelengthIfDissolved;
  } else if (claimRunnerUp(trial.index, trial.codelengthIfDissolved, result.bestCodelength)) {
    m_runnerUp.tree = tree();
  }
}

// Make the trial the runner-up if it is better than that. Returns whether its tree is needed, which
// it is not when it could not become shorter than the best one, whose codelength only falls.
bool ColumnarRun::claimRunnerUp(unsigned int trialIndex, double codelengthIfDissolved, double bestCodelength)
{
  if (!m_runnerUp.isWorseThan(codelengthIfDissolved, trialIndex))
    return false;
  m_runnerUp = { NodePaths(), codelengthIfDissolved, trialIndex };
  return codelengthIfDissolved < bestCodelength - tolerance;
}

// ===================================================
// After the trials
// ===================================================

bool ColumnarRun::improveBest(RunResult& result, unsigned long firstTrialSeed)
{
  if (m_keepsGivenTree)
    return false;
  // A run with one trial has not listed its tree, which is the one in memory
  if (result.bestTree.empty())
    result.bestTree = leafPaths(m_search);
  if (result.bestTree.empty())
    return false;

  PostProcessingLog log;
  const bool searchHasBestTrial = !result.bestTreeNeedsRestore && result.bestTrialIndex + 1 == result.numTrials();
  double previous = result.bestCodelength;

  const bool rescued = rescueFlat(result, firstTrialSeed);
  if (rescued)
    log.status("Flat rescue", FMT_STRING("every trial collapsed to one module; two-level search {} -> {}"), text::toPrecision(previous), text::toPrecision(result.bestCodelength));

  previous = result.bestCodelength;
  const bool repaired = repairBest(result);
  if (repaired)
    log.status("Deep repair", FMT_STRING("codelength {} -> {}"), text::toPrecision(previous), text::toPrecision(result.bestCodelength));

  // The search keeps all leaf nodes on the same level, so the modules that do not pay for their
  // codebook are dissolved last. A flat tree has none.
  bool dissolved = false;
  const auto dissolveOther = [&] {
    previous = result.bestCodelength;
    if (!dissolveRunnerUp(result))
      return;
    log.status("Dissolve", FMT_STRING("trial {}: codelength {} -> {}"), result.bestTrialIndex + 1, text::toPrecision(previous), text::toPrecision(result.bestCodelength));
    dissolved = true;
  };

  // That can change the order of the trials: on netsci -C -N10 the best tree is dissolved to
  // 4.0489 and that of another trial to 4.0236. Every trial has told what it would get to, so if
  // that is all that has happened, and the runner-up gets lower, dissolve that one instead.
  const double unknown = std::numeric_limits<double>::lowest();
  const bool runnerUpGetsLower = m_bestIfDissolved > unknown && m_runnerUp.codelength > unknown && m_runnerUp.codelength < m_bestIfDissolved - tolerance;
  if (!repaired && !rescued && runnerUpGetsLower)
    dissolveOther();

  if (!dissolved && !m_config.twoLevel && !isTwoLevel(result.bestTree)) {
    auto timer = m_timing.scope("dissolve_s");
    previous = result.bestCodelength;
    const bool treeIsInMemory = !repaired && !rescued && searchHasBestTrial;
    if (m_mainSearch.dissolve(result.bestTree, result.bestCodelength, treeIsInMemory)) {
      log.status("Dissolve", FMT_STRING("unprofitable levels: codelength {} -> {}"), text::toPrecision(previous), text::toPrecision(result.bestCodelength));
      dissolved = true;
    }
  }

  // The runner-up again, when the repair has changed the best tree, or its codelength was not known
  if (m_runnerUp.trialIndex != result.bestTrialIndex && m_runnerUp.codelength < result.bestCodelength - tolerance)
    dissolveOther();

  m_runnerUp.tree = NodePaths();
  m_bestDeep.tree = NodePaths();
  m_mainSearch.releaseStack();

  const bool changed = rescued || repaired || dissolved;
  if (changed) {
    // Dissolving leaves the tree in the search
    if (!dissolved) {
      Log::ScopedMute mute;
      m_search.initTree(result.bestTree);
      m_mainSearch.scoreNodes();
    }
    m_search.setHierarchicalCodelength(result.bestCodelength);
    std::ostringstream statistics;
    const auto levels = perLevelCodelength(m_search.root());
    printPerLevelCodelength(levels, statistics);
    result.bestStatistics = statistics.str();
    result.bestNumLevels = static_cast<unsigned int>(levels.size());
    result.searchHasBestTree = true;
  }
  log.close(result.bestCodelength);
  return changed;
}

// Every trial ended in modules that are worse than one module, and fell back to that. On networks of
// overlapping states the hierarchy grows from the wrong building blocks, while the two-level
// search with the same seed gets 12-14 % below one module (om3 and om4 -C -d -N1: 7.97 and 7.98
// against 6.82 and 6.86). Not from a given partition, which is given back when nothing is
// better.
bool ColumnarRun::rescueFlat(RunResult& result, unsigned long firstTrialSeed)
{
  if (m_config.twoLevel || !m_config.clusterDataFile.empty() || m_oneLevelCodelength < 0.0 || result.bestCodelength < m_oneLevelCodelength - tolerance)
    return false;
  auto timer = m_timing.scope("flat_rescue_s");
  const double codelength = m_mainSearch.searchTwoLevel(firstTrialSeed, result.bestCodelength, result.bestTree);
  if (codelength >= result.bestCodelength - tolerance)
    return false;
  result.bestCodelength = codelength;
  return true;
}

bool ColumnarRun::repairBest(RunResult& result)
{
  const bool isDeep = !m_config.twoLevel && !isTwoLevel(result.bestTree);
  if (isDeep && !ColumnarHierarchy::hierarchicalWinnerRepairEnabled())
    return false;
  auto timer = m_timing.scope("deep_repair_s");
  // The fresh discovery is where the time goes. One trial pays for it only if its search showed
  // the sign of a network that needs it (malaria -C -N1: 0.36 -> 0.96 s).
  const bool freshDiscovery = m_config.numTrials > 1 || m_mainSearch.regroupEscalated();
  bool repaired = m_mainSearch.repair(result.bestTree, result.bestCodelength, freshDiscovery);

  if (!isDeep && !m_bestDeep.tree.empty()) {
    double codelength = m_bestDeep.codelength;
    if (m_mainSearch.repair(m_bestDeep.tree, codelength, freshDiscovery) && codelength < result.bestCodelength - tolerance) {
      result.bestTree = std::move(m_bestDeep.tree);
      result.bestCodelength = codelength;
      result.bestTrialIndex = m_bestDeep.trialIndex;
      repaired = true;
    }
  }
  return repaired;
}

// Kept only if it gets shorter than the best tree. Not repaired first.
bool ColumnarRun::dissolveRunnerUp(RunResult& result)
{
  if (m_runnerUp.tree.empty())
    return false;
  auto timer = m_timing.scope("dissolve_s");
  double codelength = result.bestCodelength;
  if (!m_mainSearch.dissolve(m_runnerUp.tree, codelength, false))
    return false;
  result.bestTree = std::move(m_runnerUp.tree);
  m_runnerUp.tree.clear();
  result.bestCodelength = codelength;
  result.bestTrialIndex = m_runnerUp.trialIndex;
  return true;
}

} // namespace infomap
