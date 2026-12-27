/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapBase.h"
#include "RunReports.h"
#include "RunSession.h"
#include "RunSummary.h"
#include "../utils/Console.h"
#include "../utils/TimingRegistry.h"
#include "../utils/format.h"

#include <map>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace infomap {

InfomapBase& InfomapBase::setInitialPartitionRows(const std::vector<unsigned int>& layerIds,
                                                  const std::vector<unsigned int>& nodeIds,
                                                  const std::vector<unsigned int>& moduleIds)
{
  if (nodeIds.size() != moduleIds.size())
    throw std::invalid_argument("setInitialPartition: node/module arrays must have equal length");
  m_initialPartition.layerIds = layerIds;
  m_initialPartition.nodeIds = nodeIds;
  m_initialPartition.moduleIds = moduleIds;
  return *this;
}

void InfomapBase::run(const std::string& parameters)
{
  Config& config = getConfig();
  m_run.elapsedTime = Stopwatch(true);
  m_run.startDate = Date();

  std::string currentParameters = fmt::format(FMT_STRING("{}{}{}"), m_initialParameters, parameters.empty() ? "" : " ", parameters);
  if (currentParameters != m_currentParameters) {
    m_currentParameters = currentParameters;
    setConfig(Config(m_currentParameters, config.isCLI));
    m_network.setConfig(config);
  }

  Log::init(config.verbosity, config.silent, config.verboseNumberPrecision);

  printRunStart(config, m_run.startDate, static_cast<unsigned int>(m_initialPartition.size()));
#ifdef _OPENMP
  {
    // No thread count here: the budget is only resolved when the run starts, and
    // the Threads section reports it. Opening a team to count it printed the
    // OpenMP default instead, and started that many threads before the budget
    // applied.
    Console console;
    Log().print("{} Runtime    OpenMP {}\n", console.bullet(), _OPENMP);
  }
#endif

  m_network.postProcessInputData();
  if (m_network.numNodes() == 0) {
    m_network.readInputData(config.networkFile);
  }

  if (!config.metaDataFile.empty()) {
    initMetaData(config.metaDataFile);
  }

  run(m_network);

  printRunEnd(m_run.endDate, m_run.elapsedTime);
}

void InfomapBase::run(Network& network)
{
  Log::precision(getConfig().verboseNumberPrecision);

  m_runControl.start();
  m_runControl.askInterruptHandler();
  m_runControl.throwIfInterrupted();

  TimingRegistry timing;
  Stopwatch totalTimer(true);
  RunSession runSession(m_search, m_runControl, { network, m_initialPartition, m_inputIdentityFromRead }, m_run, timing);
  const auto result = runSession.run();
  m_run.elapsedTime.stop();
  m_run.endDate = Date();
  runSession.restoreBestTrial(result);
  {
    auto timer = timing.scope("summary_s");
    printRunSummary(result, runSession.partitionResult());
  }
  totalTimer.stop();
  timing.setPhase("total_s", totalTimer.getElapsedTimeInSec());
  writeRunReports(result, runSession.partitionResult(), runSession.networkSize(), runSession.threadBudget(), timing);
}

std::map<unsigned int, std::vector<unsigned int>> InfomapBase::getMultilevelModules(bool states)
{
  if (getConfig().haveMemory() && !states) {
    throw std::runtime_error("Cannot get multilevel modules on higher-order network without states.");
  }
  unsigned int maxDepth = maxTreeDepth();
  unsigned int numModuleLevels = maxDepth - 1;
  std::map<unsigned int, std::vector<unsigned int>> modules;
  if (maxDepth < 2) return modules;
  for (unsigned int level = 1; level <= numModuleLevels; ++level) {
    for (auto it(iterLeafNodes(static_cast<int>(level))); !it.isEnd(); ++it) {
      auto& node = *it;
      auto nodeId = states ? node.stateId : node.physicalId;
      modules[nodeId].push_back(it.moduleId());
    }
  }
  return modules;
}

std::ostream& operator<<(std::ostream& out, const InfomapBase& infomap)
{
  return infomap.toString(out);
}

} // namespace infomap
