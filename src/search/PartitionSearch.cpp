/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "tree/HierarchicalSearch.h"
#include "SearchInvariants.h"
#include "SearchLog.h"
#include "TreeFlow.h"
#include "tree/TwoLevelSearch.h"
#include "../core/ModuleTree.h"
#include "../network/Network.h"
#include "../objective/MapEquationBase.h"
#include "../utils/convert.h"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

PartitionSearch::PartitionSearch(const Config& config, RunControl& control)
    : m_config(config), m_control(control), m_rand(engineSeed(config)), m_tree(m_config, true), m_nodesAreModules(false)
{
  initOptimizer();
}

PartitionSearch::PartitionSearch(const PartitionSearch& parent, Config config, bool nodesAreModules)
    : m_config(std::move(config)), m_control(parent.m_control), m_rand(parent.m_rand), m_tree(m_config, false), m_nodesAreModules(nodesAreModules)
{
  m_rand.seed(engineSeed(m_config));
  initOptimizer();
  // It minimises a part of the codelength of the parent, so the objective is set up alike
  MapEquationBase& objective = m_tree.objective();
  objective.setSampleSize(parent.m_tree.objective().sampleSize());
  objective.setParameters(parent.m_tree.objective().parameters());
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeSubSearch(Config config) const
{
  std::unique_ptr<PartitionSearch> search(new PartitionSearch(*this, std::move(config), m_nodesAreModules));
  // Its modules are not the top modules of the tree: see Config::forSubInfomap()
  ObjectiveParameters parameters = search->m_tree.objective().parameters();
  parameters.preferredNumModules = search->m_config.preferredNumberOfModules;
  search->m_tree.objective().setParameters(parameters);
  return search;
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeCoarseTuneSearch(const InfoNode& module) const
{
  Config config = m_config.forSubInfomap();
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (m_config.lossy && m_tree.objective().isNoiseModule(module))
    config.lossy = false;
#else
  (void)module;
#endif
  config.twoLevel = true;
  config.tuneIterationLimit = 1;
  return makeSubSearch(std::move(config));
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeSuperSearch(unsigned int tuneIterationLimit) const
{
  Config config = m_config.forSuperInfomap();
  config.twoLevel = true;
  config.tuneIterationLimit = tuneIterationLimit;
  return std::unique_ptr<PartitionSearch>(new PartitionSearch(*this, std::move(config), true));
}

void PartitionSearch::initOptimizer()
{
  m_optimizer = m_nodesAreModules ? makeSuperOptimizer(*this, m_config) : makeOptimizer(*this, m_config);
}

void PartitionSearch::initNetwork(const Network& network, const NetworkFlow& flow)
{
  initNetwork(network, flow, calcLinkStatistics(network, m_config.isUndirectedFlow()), nullptr);
}

void PartitionSearch::initNetwork(const Network& network, const NetworkFlow& flow, LinkStatistics links, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  prepareForNetwork(network);
  m_tree.makeLeafNodes(network, flow, std::move(links), std::move(leafLevel));
  scoreNetwork(network, flow);
}

void PartitionSearch::initNetwork(const Network& network, const NetworkFlow& flow, const PartitionTree& other, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  prepareForNetwork(network);
  m_tree.makeLeafNodes(network, flow, other, std::move(leafLevel));
  scoreNetwork(network, flow);
}

void PartitionSearch::prepareForNetwork(const Network& network)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  m_config.numMetaDataDimensions = network.numMetaDataColumns();
  initOptimizer();
}

void PartitionSearch::scoreNetwork(const Network& network, const NetworkFlow& flow)
{
  m_tree.objective().initLeafNodes(m_tree.root(), network, flow);

  // Before scoreLeafNodes() prices the network with it
  if (m_config.entropyBiasCorrection)
    m_tree.objective().setNetworkProperties(network, m_config.isUndirectedClustering());

  m_tree.scoreLeafNodes();
  observeStart(m_tree);
}

void PartitionSearch::initSubNetwork(const PartitionTree& source, InfoNode& module)
{
  m_tree.makeLeafNodes(source, module, false);
  scoreSubNetwork();
  observeStartWithin(m_tree, module, m_nodesAreModules, false);
}

void PartitionSearch::initSuperNetwork(PartitionTree& source, bool onlyLinkedModules)
{
  m_tree.makeLeafNodes(source, source.root(), onlyLinkedModules);
  m_tree.objective().useModulesAsNodes(m_tree.root());
  scoreSubNetwork();
  observeStartWithin(m_tree, source.root(), m_nodesAreModules, onlyLinkedModules);
}

void PartitionSearch::scoreSubNetwork()
{
  // Before scoreLeafNodes() prices the one-level codelength with it.
  m_tree.objective().setNumNodes(m_tree.numLeafNodes());

  m_tree.scoreLeafNodes();
}

void PartitionSearch::run()
{
  if (m_config.twoLevel)
    TwoLevelSearch(*this).run();
  else
    hierarchicalPartition(*this);
}

std::string PartitionSearch::codelengthText() const
{
  return isLogVisible() ? text::stringify(m_tree.objective()) : std::string();
}

void PartitionSearch::setActiveNetworkFromChildrenOfRoot()
{
  InfoNode& root = m_tree.root();
  m_moduleNodes.resize(root.childDegree());
  std::transform(root.begin(), root.end(), m_moduleNodes.begin(), [](InfoNode& node) { return &node; });
  ModuleTree::numberNodes(m_moduleNodes);
  m_activeNetwork = &m_moduleNodes;
}

void PartitionSearch::gatherTopModules()
{
  if (m_tree.moduleTree().gatherTopModules())
    setActiveNetworkFromChildrenOfRoot();
}

} // namespace infomap
