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
#include "RunWarnings.h"
#include "../utils/format.h"

#include <map>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  // The network is read and its layers are expanded with the settings of a run. They are not for
  // what is added to it after the run, so give it its own back, also when the run throws.
  class ScopedNetworkConfig {
  public:
    ScopedNetworkConfig(Network& network, const Config& config)
        : m_network(network), m_previous(network.config()) { m_network.setConfig(config); }

    ~ScopedNetworkConfig() { m_network.setConfig(std::move(m_previous)); }

    ScopedNetworkConfig(const ScopedNetworkConfig&) = delete;
    ScopedNetworkConfig& operator=(const ScopedNetworkConfig&) = delete;

  private:
    Network& m_network;
    Config m_previous;
  };

  // The meta data file of a run is for that run only, so give the network what it had of its own back
  class ScopedMetaData {
  public:
    explicit ScopedMetaData(Network& network) : m_network(network), m_previous(network.metaData()) {}

    ~ScopedMetaData() { m_network.setMetaData(std::move(m_previous)); }

    ScopedMetaData(const ScopedMetaData&) = delete;
    ScopedMetaData& operator=(const ScopedMetaData&) = delete;

  private:
    Network& m_network;
    std::map<unsigned int, std::vector<int>> m_previous;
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
  m_run.elapsedTime = Stopwatch::started();
  m_run.startDate = Date();
  setRunParameters(parameters);
  const Config& config = getConfig();
  const ScopedNetworkConfig scopedNetworkConfig(m_network, config);
  Log::init(config.verbosity, config.silent, config.verboseNumberPrecision);

  printRunStart(config, m_run.startDate, static_cast<unsigned int>(m_initialPartition.size()));
  readNetwork();
  const ScopedMetaData scopedMetaData(m_network);
  if (!config.metaDataFile.empty())
    initMetaData(config.metaDataFile);

  run(m_network);

  printRunEnd(m_run.endDate, m_run.elapsedTime);
}

// Those of this run come after those that the instance was made with
void InfomapBase::setRunParameters(const std::string& parameters)
{
  Config& config = getConfig();
  const std::string currentParameters = fmt::format(FMT_STRING("{}{}{}"), m_initialParameters, parameters.empty() ? "" : " ", parameters);
  if (currentParameters != m_currentParameters) {
    m_currentParameters = currentParameters;
    setConfig(Config(m_currentParameters, config.isCLI));
  } else if (m_run.isFlowModelReplaced) {
    // The settings are those that the last run ended with. The network expands its layers by
    // the flow model that was asked for, as undirected links are listed in both directions.
    config.flowModel = m_run.replacedFlowModel;
  }
  m_run.isFlowModelReplaced = false;
}

// From the file in the settings, unless the network has been built already
void InfomapBase::readNetwork()
{
  m_network.postProcessInputData();
  if (m_network.numNodes() == 0)
    m_network.readInputData(getConfig().networkFile);
  else
    warnAboutLinksNotLeftOut(getConfig(), m_network);
}

void InfomapBase::run(Network& network)
{
  Log::precision(getConfig().verboseNumberPrecision);

  m_runControl.start();
  m_runControl.askInterruptHandler();
  m_runControl.throwIfInterrupted();

  RunSession(m_search, m_runControl, network, m_flow, m_initialPartition, m_run).run();
}

const NetworkFlow& InfomapBase::flow() const
{
  static const NetworkFlow none;
  return m_flow.isOf(m_network) ? m_flow : none;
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
