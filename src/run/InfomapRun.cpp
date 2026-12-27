/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunReports.h"
#include "RunSession.h"
#include "RunSummary.h"
#include "../core/InfomapBase.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/TimingRegistry.h"
#include "../utils/format.h"

#include <string>

namespace infomap {

void InfomapBase::run(const std::string& parameters)
{
  Config& config = getConfig();
  m_elapsedTime = Stopwatch(true);
  m_startDate = Date();

  std::string currentParameters = fmt::format(FMT_STRING("{}{}{}"), m_initialParameters, parameters.empty() ? "" : " ", parameters);
  if (currentParameters != m_currentParameters) {
    m_currentParameters = currentParameters;
    setConfig(Config(m_currentParameters, config.isCLI));
    m_network.setConfig(config);
  }

  Log::init(config.verbosity, config.silent, config.verboseNumberPrecision);

  printRunStart(config, m_startDate, static_cast<unsigned int>(m_initialPartition.size()));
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

  printRunEnd(m_endDate, m_elapsedTime);
}

void InfomapBase::run(Network& network)
{
  // Set here rather than in the constructor, which also makes the workers of parallel trials,
  // inside a parallel region
  Log::precision(getConfig().verboseNumberPrecision);

  m_runControl.start();
  m_runControl.askInterruptHandler();
  m_runControl.throwIfInterrupted();

  TimingRegistry timing;
  Stopwatch totalTimer(true);
  RunSession runSession(*this, network, timing);
  const auto result = runSession.run();
  m_elapsedTime.stop();
  m_endDate = Date();
  runSession.restoreBestTrial(result);
  {
    auto timer = timing.scope("summary_s");
    printRunSummary(result, *this, network);
  }
  totalTimer.stop();
  timing.setPhase("total_s", totalTimer.getElapsedTimeInSec());
  writeRunReports(result, *this, runSession.networkSize(), runSession.threadBudget(), timing);
}

} // namespace infomap
