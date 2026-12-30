/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "tree/HierarchicalSearch.h"
#include "SearchLog.h"
#include "TreeFlow.h"
#include "tree/TwoLevelSearch.h"
#include "../network/Network.h"
#include "../utils/Console.h"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

PartitionSearch::PartitionSearch(const Config& config, RunControl& control)
    : m_config(config), m_control(control), m_rand(engineSeed(config)), m_tree(m_config, true)
{
  initOptimizer();
}

PartitionSearch::PartitionSearch(const PartitionSearch& parent, Config config)
    : m_config(std::move(config)), m_control(parent.m_control), m_rand(parent.m_rand), m_tree(m_config, false)
{
  m_rand.seed(engineSeed(m_config));
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeSubSearch(Config config) const
{
  std::unique_ptr<PartitionSearch> search(new PartitionSearch(*this, std::move(config)));
  search->initOptimizer();
  // The entropy bias correction is based on the size of the whole network
  search->m_tree.objective().setSampleSize(m_tree.objective().sampleSize());
  // Its network is built from the edges of the nodes of this search
  search->m_tree.readEdgesOf(m_tree);
  return search;
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeCoarseTuneSearch(const ModuleNode& module) const
{
  Config config = m_config.forSubInfomap();
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (m_config.lossy && m_tree.objective().isNoiseModule(module)) {
    config.lossy = false;
    // The lossy objective does not apply it
    config.entropyBiasCorrection = false;
  }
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
  std::unique_ptr<PartitionSearch> search(new PartitionSearch(*this, std::move(config)));
  // The search moves whole modules, so it needs no objective for memory or meta data, and it
  // counts no teleportation. It minimises the index codelength of this search, which its
  // codelength is compared with, so the rest of the objective is set up alike.
  search->m_optimizer = makeSuperOptimizer(*search, m_config);
  search->m_tree.objective().setSampleSize(m_tree.objective().sampleSize());
  search->m_tree.objective().setParameters(m_tree.objective().parameters());
  return search;
}

void PartitionSearch::initOptimizer() { m_optimizer = makeOptimizer(*this, m_config); }

void PartitionSearch::initNetwork(const Network& network)
{
  initNetwork(network, calcLinkStatistics(network, m_config.isUndirectedFlow()), nullptr);
}

void PartitionSearch::initNetwork(const Network& network, LinkStatistics links, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  prepareForNetwork(network);
  m_tree.makeLeafNodes(network, std::move(links), std::move(leafLevel));
  scoreNetwork(network);
}

void PartitionSearch::initNetwork(const Network& network, const PartitionTree& other, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  prepareForNetwork(network);
  m_tree.makeLeafNodes(network, other, std::move(leafLevel));
  scoreNetwork(network);
}

void PartitionSearch::prepareForNetwork(const Network& network)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  m_config.numMetaDataDimensions = network.numMetaDataColumns();
  initOptimizer();
}

void PartitionSearch::scoreNetwork(const Network& network)
{
  m_tree.objective().initLeafNodes(m_tree.root(), network);

  // Before scoreLeafNodes() prices the network with it
  if (m_config.entropyBiasCorrection)
    m_tree.objective().setNetworkProperties(network);

  m_tree.scoreLeafNodes();
}

void PartitionSearch::initNetwork(ModuleNode& parent, bool asSuperNetwork, bool onlyLinkedNodes)
{
  m_tree.makeLeafNodes(parent, onlyLinkedNodes);

  if (asSuperNetwork)
    m_tree.objective().useModulesAsNodes(m_tree.root());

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
  ModuleNode& root = m_tree.root();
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
