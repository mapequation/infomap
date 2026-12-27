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

#include <stdexcept>
#include <string>

namespace infomap {

void InfomapBase::run(const std::string& parameters)
{
  if (!isMainInfomap()) {
    runPartition();
    return;
  }

  m_elapsedTime = Stopwatch(true);
  m_startDate = Date();

  std::string currentParameters = fmt::format(FMT_STRING("{}{}{}"), m_initialParameters, parameters.empty() ? "" : " ", parameters);
  if (currentParameters != m_currentParameters) {
    m_currentParameters = currentParameters;
    setConfig(Config(m_currentParameters, m_config.isCLI));
    m_network.setConfig(m_config);
  }

  Log::init(m_config.verbosity, m_config.silent, m_config.verboseNumberPrecision);

  printRunStart(m_config, m_startDate, static_cast<unsigned int>(m_initialPartition.size()));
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
    m_network.readInputData(m_config.networkFile);
  }

  if (!m_config.metaDataFile.empty()) {
    initMetaData(m_config.metaDataFile);
  }

  run(m_network);

  printRunEnd(m_endDate, m_elapsedTime);
}

void InfomapBase::run(Network& network)
{
  if (!isMainInfomap())
    throw std::logic_error("Can't run a non-main Infomap with an input network");

  // Set here rather than in the constructor, which also builds the sub-Infomaps
  // inside the parallel regions.
  Log::precision(m_config.verboseNumberPrecision);

  // Stamp the owner thread (gates the callback) and clear any leftover cancel so
  // the instance is reusable after an interrupted run. The team count
  // starts over for the same reason: it describes this run, not the instance.
  m_ownerThreadId = std::this_thread::get_id();
  m_cancelRequested.store(false, std::memory_order_relaxed);
  m_largestTeamSize.store(1, std::memory_order_relaxed);
  pollInterrupt();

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
