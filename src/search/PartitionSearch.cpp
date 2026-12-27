/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "InfomapOptimizer.h"
#include "SearchLog.h"
#include "../core/BiasedMapEquation.h"
#include "../core/LossyMapEquation.h"
#include "../core/MemMapEquation.h"
#include "../core/MetaMapEquation.h"
#include "../core/RegularizedMultilayerMapEquation.h"
#include "../utils/Console.h"
#include "../utils/infomath.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace infomap {

PartitionSearch::PartitionSearch(const Config& config, RunControl& control)
    : m_config(config), m_control(control), m_rand(engineSeed(config)), m_isMain(true)
{
  initOptimizer();
}

PartitionSearch::PartitionSearch(const PartitionSearch& parent, const Config& config)
    : m_config(config), m_control(parent.m_control), m_rand(parent.m_rand), m_isMain(false), m_asksInterruptHandler(parent.m_asksInterruptHandler)
{
  // The root has no pool of its own but may allocate from this one
  m_root.m_pool = &m_nodePool;
  m_rand.seed(engineSeed(config));
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeSubSearch(const Config& config) const
{
  std::unique_ptr<PartitionSearch> search(new PartitionSearch(*this, config));
  search->initOptimizer();
  // The entropy bias correction is based on the size of the whole network
  search->objective().setSampleSize(objective().sampleSize());
  // Its network is built from the edges of the nodes of this search
  search->m_virtualLeafEdges = m_virtualLeafEdges;
  return search;
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeCoarseTuneSearch(const InfoNode& module) const
{
  Config config = m_config.forSubInfomap();
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (m_config.lossy && isLossyNoiseModule(module)) {
    config.lossy = false;
    // The lossy objective does not apply it
    config.entropyBiasCorrection = false;
  }
#else
  (void)module;
#endif
  config.twoLevel = true;
  config.tuneIterationLimit = 1;
  return makeSubSearch(config);
}

std::unique_ptr<PartitionSearch> PartitionSearch::makeSuperSearch() const
{
  Config config = m_config.forSuperInfomap();
  config.twoLevel = true;
  std::unique_ptr<PartitionSearch> search(new PartitionSearch(*this, config));
  // The search moves whole modules, so it needs no objective for memory or meta data, and it
  // counts no teleportation. It minimises the index codelength of this search, which its
  // codelength is compared with, so the rest of the objective is set up alike.
  search->m_optimizer = std::make_unique<InfomapOptimizer<BiasedMapEquation>>();
  search->m_optimizer->init(search.get(), Config());
  search->objective().setSampleSize(objective().sampleSize());
  search->objective().setParameters(objective().parameters());
  return search;
}

void PartitionSearch::initOptimizer()
{
  // The value-member root is never pool-freed (isRoot() guards every free path),
  // but it can allocate (e.g. the middle node in replaceChildrenWithOneNode), so
  // it needs the pool of this search. Idempotent: initOptimizer may run twice.
  m_root.m_pool = &m_nodePool;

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
  // haveMemoryInput() false so that neither setStateInput() nor setMultilayerInput()
  // runs (fixture intra_identity_states.net). The setters reach this guard because
  // adaptDefaults() runs while a Config is built from flags and never again: on a
  // constructed instance nothing re-validates, so setDirected(true) and
  // setFlowModel(directed) land here rather than at parse time. So does an embedder
  // assigning flowModel on a Config directly, which leaves flowModelIsSet false and is
  // invisible to adaptDefaults even in the Config-then-adaptDefaults order. All four
  // routes are pinned in test_lossy.cpp.
  if (m_config.lossy) {
    if (m_config.haveMetaData() || m_config.haveMemory() || m_config.isMultilayerNetwork())
      throw std::runtime_error("--lossy does not support memory, multilayer or meta-data input");
    // undirdir has an undirected steady state but a directed coding, which the lossy
    // objective does not price, and the flag check rejects it too.
    if (!m_config.isUndirectedClustering())
      throw std::runtime_error("--lossy requires undirected flow");
  }
#endif
  if (m_config.haveMetaData()) {
    m_optimizer = std::make_unique<InfomapOptimizer<MetaMapEquation>>();
  } else if (m_config.haveMemory()) {
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
    if (m_config.isRegularizedMultilayerFlow()) {
      m_optimizer = std::make_unique<InfomapOptimizer<RegularizedMultilayerMapEquation>>();
    } else {
      m_optimizer = std::make_unique<InfomapOptimizer<MemMapEquation>>();
    }
#else
    m_optimizer = std::make_unique<InfomapOptimizer<MemMapEquation>>();
#endif
  } else {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (m_config.lossy) {
      m_optimizer = std::make_unique<InfomapOptimizer<LossyMapEquation>>();
    } else {
      m_optimizer = std::make_unique<InfomapOptimizer<BiasedMapEquation>>();
    }
#else
    m_optimizer = std::make_unique<InfomapOptimizer<BiasedMapEquation>>();
#endif
  }
  m_optimizer->init(this, m_config);
}

std::string PartitionSearch::codelengthText() const
{
  return isLogVisible() ? io::stringify(objective()) : std::string();
}

unsigned int PartitionSearch::depthOfFirstLeaf() const noexcept
{
  unsigned int depth = 0;
  InfoNode* n = m_root.firstChild;
  while (n != nullptr) {
    ++depth;
    n = n->firstChild;
  }
  return depth;
}

unsigned int PartitionSearch::maxTreeDepth() const
{
  unsigned int maxDepth = 0;
  for (auto it = m_root.begin_tree(); !it.isEnd(); ++it) {
    const InfoNode& node = *it;
    if (node.isLeaf()) {
      if (it.depth() > maxDepth) {
        maxDepth = it.depth();
      }
    }
  }
  return maxDepth;
}

unsigned int PartitionSearch::calculateNumNonTrivialTopModules() const
{
  if (m_root.childDegree() == 1)
    return 0;
  unsigned int numNonTrivialTopModules = 0;
  for (auto& module : m_root) {
    if (module.childDegree() > 1)
      ++numNonTrivialTopModules;
  }
  return numNonTrivialTopModules;
}

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
bool PartitionSearch::isLossyNoiseModule(const InfoNode& module) const
{
  // A module is noise iff its naming overhead exceeds the priced dynamics it covers.
  const double loss = infomath::plogp(module.data.flow) - module.lossyFlowLogFlow;
  return loss > m_config.lossyLambda * module.lossyEntropy + 1e-12;
}

std::vector<unsigned int> PartitionSearch::noiseTopModules() const
{
  std::vector<unsigned int> noise;
  if (!m_config.lossy)
    return noise;
  unsigned int index = 1;
  for (const InfoNode& module : m_root) {
    if (isLossyNoiseModule(module))
      noise.push_back(index);
    ++index;
  }
  return noise;
}
#endif

double PartitionSearch::calcCodelengthOnTree(InfoNode& root, bool includeRoot) const
{
  double totalCodelength = 0.0;
  // Calculate enter/exit flow (assuming 0 by default)
  for (auto& node : root.infomapTree()) {
    if (node.isLeaf() || (!includeRoot && node.isRoot()))
      continue;
    node.codelength = calcCodelength(node);
    totalCodelength += node.codelength;
  }
  // Added to the total only, never written into a node's codelength: the term
  // belongs to the partition, and the two callers that pass includeRoot=false do
  // so for the per-node side effect and discard this return value.
  return totalCodelength + calcTreeCodelengthCost(root.childDegree());
}

void PartitionSearch::setActiveNetworkFromChildrenOfRoot()
{
  m_moduleNodes.resize(m_root.childDegree());
  unsigned int i = 0;
  for (auto& node : m_root)
    m_moduleNodes[i++] = &node;
  m_activeNetwork = &m_moduleNodes;
}

unsigned int PartitionSearch::removeModules()
{
  // Flatten until every child of root is a leaf, and not by the depth of the first leaf:
  // the branches of the tree can differ in depth.
  auto rootHasModuleChild = [this]() {
    for (auto& child : m_root)
      if (!child.isLeaf())
        return true;
    return false;
  };

  unsigned int numLevelsDeleted = 0;
  while (rootHasModuleChild()) {
    m_root.replaceChildrenWithGrandChildren();
    ++numLevelsDeleted;
  }
  if (numLevelsDeleted > 0) {
    Console::detail(2, "removed {} levels of modules", numLevelsDeleted);
  }
  return numLevelsDeleted;
}

unsigned int PartitionSearch::removeSubModules(bool recalculateCodelengthOnTree)
{
  // Loop on "any top module still has a module child", as removeModules does, since the
  // branches of the tree can differ in depth.
  auto anyModuleHasModuleChild = [this]() {
    for (auto& module : m_root)
      for (auto& child : module)
        if (!child.isLeaf())
          return true;
    return false;
  };

  unsigned int numLevelsDeleted = 0;
  while (anyModuleHasModuleChild()) {
    for (InfoNode& module : m_root)
      module.replaceChildrenWithGrandChildren();
    ++numLevelsDeleted;
  }
  if (numLevelsDeleted > 0) {
    Console::detail(2, "removed {} levels of sub-modules", numLevelsDeleted);
    if (recalculateCodelengthOnTree)
      calcCodelengthOnTree(m_root, false);
  }
  return numLevelsDeleted;
}

} // namespace infomap
