/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapBase.h"
#include "ResultTables.h"
#include "RunSession.h"
#include "RunSummary.h"
#include "../utils/format.h"

#include <map>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace infomap {

namespace {

  // Gives a network its own link filter back after a run that had another
  class LinkFilterScope {
  public:
    explicit LinkFilterScope(Network& network) : m_network(network), m_filter(network.linkFilter()) {}
    ~LinkFilterScope() { m_network.setLinkFilter(m_filter); }

    LinkFilterScope(const LinkFilterScope&) = delete;
    LinkFilterScope& operator=(const LinkFilterScope&) = delete;
    LinkFilterScope(LinkFilterScope&&) = delete;
    LinkFilterScope& operator=(LinkFilterScope&&) = delete;

  private:
    Network& m_network;
    Network::LinkFilter m_filter;
  };

} // namespace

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
  // The settings are those that the last run ended with. The network expands its layers by the flow
  // model that was asked for, as undirected links are listed in both directions.
  m_run.restoreSettings(config);
  if (currentParameters != m_currentParameters) {
    m_currentParameters = currentParameters;
    setConfig(Config(m_currentParameters, config.isCLI));
  }
  // Links that are added after this run are not left out by options that only this run was given.
  // Without such options, the settings are those of the instance.
  const bool isFilterOfInstance = m_ownNetwork != nullptr && parameters.empty();
  const auto linkFilterScope = isFilterOfInstance ? nullptr : std::make_unique<LinkFilterScope>(m_network);
  m_network.setConfig(config);

  m_network.forgetMetaDataOfRun();

  Log::init(config.verbosity, config.silent, config.verboseNumberPrecision);

  printRunStart(config, m_run.startDate, static_cast<unsigned int>(m_initialPartition.size()));
  m_network.postProcessInputData();
  if (m_network.numNodes() == 0)
    m_network.readInputData(config.networkFile);

  if (!config.metaDataFile.empty())
    m_network.readMetaDataOfRun(config.metaDataFile);

  run(m_network);

  printRunEnd(m_run.endDate, m_run.elapsedTime);
}

void InfomapBase::run(Network& network)
{
  m_run.restoreSettings(getConfig());
  Log::precision(getConfig().verboseNumberPrecision);

  m_runControl.start();
  m_runControl.askInterruptHandler();
  m_runControl.throwIfInterrupted();

  RunSession(m_search, m_runControl, network, m_initialPartition, m_run).run();
}

std::map<unsigned int, std::vector<unsigned int>> InfomapBase::getMultilevelModules(bool states)
{
  return multilevelModulesByNode(result(), states);
}

std::ostream& operator<<(std::ostream& out, const InfomapBase& infomap)
{
  return infomap.toString(out);
}

} // namespace infomap
