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
#include "../objective/BipartiteMapEquation.h"
#include "../utils/Console.h"
#include "../utils/InfomapError.h"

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
#if INFOMAP_FEATURE_METADATA_ENCODING
  // Its objective reads how the groups of the coded flow lie in each other
  m_tree.setMetaDataEncodingFlow(parent.m_tree.metaDataEncodingFlow());
#endif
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

std::unique_ptr<PartitionSearch> PartitionSearch::makeCoarseTuneSearch(const InfoNode& module) const
{
  Config config = m_config.forSubInfomap();
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (m_config.lossy && m_tree.isLossyNoiseModule(module)) {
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

std::unique_ptr<PartitionSearch> PartitionSearch::makeSuperSearch() const
{
  Config config = m_config.forSuperInfomap();
  config.twoLevel = true;
  std::unique_ptr<PartitionSearch> search(new PartitionSearch(*this, std::move(config)));
  // The search moves whole modules, so it needs no objective for memory or meta data, and it
  // counts no teleportation. It minimises the index codelength of this search, which its
  // codelength is compared with, so the rest of the objective is set up alike.
  Config objectiveConfig;
  objectiveConfig.bipartite = m_config.bipartite;
  objectiveConfig.bipartiteMapEquation = m_config.bipartiteMapEquation;
  objectiveConfig.nodeTypeFlippingRate = m_config.nodeTypeFlippingRate;
  search->m_optimizer = makeOptimizer(*search, objectiveConfig);
  search->m_tree.objective().setSampleSize(m_tree.objective().sampleSize());
  search->m_tree.objective().setParameters(m_tree.objective().parameters());
  return search;
}

void PartitionSearch::initOptimizer()
{
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Config::adaptDefaults validates the constraints decidable from the flags alone
  // (teleportation, regularization, Markov time, --meta-data, an explicitly directed
  // flow model). Every input-derived constraint is validated here, because the input
  // type is not known at parse time: for memory and multilayer input this is the sole
  // check rather than a second line of defence, and it is also what catches meta-data
  // dimensions read from the file. initOptimizer() is the objective dispatch
  // point, so an embedder calling initNetwork directly is caught here too.
  //
  // The flow-model clause is narrower than it reads, and a directed edge list is not
  // what reaches it: *Arcs under an undirected flow model is parsed as undirected and
  // the model stays undirected. After parsing, flowModel is written by
  // classifyNetwork() and by the two config setters setDirected()/setFlowModel().
  // classifyNetwork() writes it only when the network was marked as directed input,
  // which happens solely in multilayer expansion; that normally throws on the clause
  // above instead, because expansion assigns state ids that differ from the physical
  // ids, and gets past it only when the expanded map is identity, leaving
  // haveMemoryInput() false so that the settings say neither state nor multilayer input
  // (fixture intra_identity_states.net). The setters reach this guard because
  // adaptDefaults() runs while a Config is built from flags and never again: on a
  // constructed instance nothing re-validates, so setDirected(true) and
  // setFlowModel(directed) land here rather than at parse time. So does an embedder
  // assigning flowModel on a Config directly, which leaves flowModelIsSet false and is
  // invisible to adaptDefaults even in the Config-then-adaptDefaults order. All four
  // routes are pinned in test_lossy.cpp.
  if (m_config.lossy) {
    if (m_config.haveMetaData() || m_config.haveMemory() || m_config.isMultilayerNetwork())
      throw InfomapError(ExitCode::InvalidArguments, "--lossy does not support memory, multilayer or meta-data input");
    // undirdir has an undirected steady state but a directed coding, which the lossy
    // objective does not price, and the flag check rejects it too.
    if (!m_config.isUndirectedClustering())
      throw InfomapError(ExitCode::InvalidArguments, "--lossy requires undirected flow");
  }
#endif
  // The input can have or ask for what the check of the flags does not see
  if (m_config.usesBipartiteMapEquation() && (m_config.haveMetaData() || m_config.haveMemory() || m_config.isMultilayerNetwork() || !m_config.isUndirectedClustering()))
    throw InfomapError(ExitCode::InvalidArguments, "--bipartite-map-equation requires undirected flow on a first-order network without meta data");
  if (m_config.usesBipartiteMapEquation() && m_config.columnarSearch)
    throw InfomapError(ExitCode::InvalidArguments, "--bipartite-map-equation cannot be combined with the columnar search");
  // The meta-data objective of this engine does not follow the teleportation within each layer
  if (m_config.isRegularizedMultilayerFlow() && m_config.haveMetaData() && !m_config.columnarSearch)
    throw InfomapError(ExitCode::InvalidArguments, "--regularized with multilayer input does not support meta data");
  m_optimizer = makeOptimizer(*this, m_config);
}

void PartitionSearch::initNetwork(Network& network, std::shared_ptr<const ColumnarLevel> leafLevel)
{
  initNetwork(network, std::move(leafLevel), network.numMetaDataColumns());
}

#if INFOMAP_FEATURE_METADATA_ENCODING
void PartitionSearch::initNetworkWithoutMetaData(Network& network)
{
  initNetwork(network, nullptr, 0);
}
#endif

void PartitionSearch::initNetwork(Network& network, std::shared_ptr<const ColumnarLevel> leafLevel, unsigned int numMetaDataDimensions)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  m_config.numMetaDataDimensions = numMetaDataDimensions;
  m_tree.makeLeafNodes(network, std::move(leafLevel));

  initOptimizer();

  // After the objective is made, and before scoreLeafNodes() prices the network with it
  if (m_config.entropyBiasCorrection)
    m_tree.objective().setNetworkProperties(network);

  m_tree.scoreLeafNodes();
}

void PartitionSearch::initNetwork(InfoNode& parent, bool asSuperNetwork, bool onlyLinkedNodes)
{
  m_tree.makeLeafNodes(parent, onlyLinkedNodes);

  if (asSuperNetwork) {
    useEnterFlowAsFlow(m_tree.root());
    if (m_config.usesBipartiteMapEquation())
      BipartiteMapEquation::useEnterDifferencesAsFlowDifferences(m_tree.root());
  }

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
  m_activeNetwork = &m_moduleNodes;
}

void PartitionSearch::gatherTopModules()
{
  if (m_tree.moduleTree().gatherTopModules())
    setActiveNetworkFromChildrenOfRoot();
}

} // namespace infomap
