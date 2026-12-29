/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPTIMIZER_CONSOLIDATION_H_
#define OPTIMIZER_CONSOLIDATION_H_

#include "ModuleLinks.h"
#include "OptimizerFor.h"
#include "../../utils/Log.h"
#if INFOMAP_CHECK_INVARIANTS
#include "../../utils/InfomapError.h"
#include "../../utils/format.h"
#endif

#include <cstddef>
#include <limits>
#include <vector>

namespace infomap {

template <typename Objective>
void OptimizerFor<Objective>::consolidateModules(bool replaceExistingModules, bool mayHaveVirtualEdges)
{
  const auto& network = m_search.activeNetwork();
#if INFOMAP_CHECK_INVARIANTS
  for (const InfoNode* node : network) {
    if (m_dense.moduleOf(*node) != node->index)
      throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("A node is in module {} but listed in module {}"), node->index, m_dense.moduleOf(*node)));
  }
#endif

  const unsigned int level = network[0]->depth();
  if (m_tree.depthOfFirstLeaf() == 1)
    replaceExistingModules = false; // The nodes are leaf nodes
  const bool nodesAreTopModules = replaceExistingModules && level == 1;
  const bool nodesAreSubModules = replaceExistingModules && level == 2;

  // Take the nodes from their parents, to put the new modules between
  auto nodes = InfoNode::takeFromParents(network);

  // Links made on demand are summed one node at a time, and the sums can be left out too
  const bool nodesHaveVirtualEdges = !config().isUndirectedClustering() && (m_tree.hasVirtualEdges(*network[0]) || m_tree.hasVirtualModuleEdges(*network[0]));
  const auto maxLinks = mayHaveVirtualEdges && !m_tree.isWithinLayers() ? m_tree.maxStoredModuleLinks() : std::numeric_limits<std::size_t>::max();
  ModuleLinks links(static_cast<unsigned int>(network.size()));
  std::vector<InfoNode*> modules;
  const auto readLinks = [&]() {
    if (nodesHaveVirtualEdges) {
      links.sumLinksOnDemand(network, m_tree, maxLinks);
      if (links.areOnlyCounted())
        m_tree.useVirtualModuleEdges(network, modules, links.degrees());
    } else {
      links.read(network, m_tree, m_dense, config().isUndirectedClustering());
    }
  };
  if (nodesAreTopModules) {
    const auto largestNodes = findLargestNodes();
    modules = mergeIntoLargestNodes(nodes, largestNodes);
    readLinks();
    // The links are read, so the modules that were merged into others can go
    renewLargestNodes(largestNodes);
    nodes.clear();
  } else {
    modules = putModulesAboveNodes(std::move(nodes));
    readLinks();
  }
  if (!nodesHaveVirtualEdges)
    links.sum();
  if (links.areOnlyCounted()) {
    m_tree.giveIdsToVirtualModules();
  } else {
    links.addTo(modules);
    m_tree.dropVirtualModuleEdges();
  }

  if (nodesAreSubModules) {
    Log(4) << "Consolidated sub-modules, removing modules...\n";
    // The sub-modules remember which module they were in
    unsigned int moduleIndex = 0;
    for (InfoNode& module : m_tree.root()) {
      for (InfoNode& subModule : module)
        subModule.index = moduleIndex;
      ++moduleIndex;
    }
    m_tree.root().replaceChildrenWithGrandChildren();
  }

  m_objective.consolidateModules(modules);
  m_consolidatedObjective = m_objective;
}

template <typename Objective>
std::vector<InfoNode*> OptimizerFor<Objective>::putModulesAboveNodes(std::vector<NodePtr> nodes)
{
  std::vector<InfoNode*> modules(nodes.size(), nullptr);
  m_tree.moduleTree().reserveNodes(numActiveModules());
  for (NodePtr& node : nodes) {
    InfoNode*& module = modules[node->index];
    if (module == nullptr) {
      module = &node->parent()->addChild(m_tree.moduleTree().makeNode(m_moduleFlowData[node->index]));
      module->index = node->index;
    }
    module->addChild(std::move(node));
  }
  releaseModuleFlow();
  return modules;
}

template <typename Objective>
std::vector<unsigned int> OptimizerFor<Objective>::findLargestNodes() const
{
  constexpr auto none = std::numeric_limits<unsigned int>::max();
  const auto& network = m_search.activeNetwork();
  std::vector<unsigned int> largestNodes(network.size(), none);
  for (unsigned int i = 0; i < network.size(); ++i) {
    unsigned int& largest = largestNodes[network[i]->index];
    if (largest == none || network[i]->childDegree() > network[largest]->childDegree())
      largest = i;
  }
  return largestNodes;
}

template <typename Objective>
std::vector<InfoNode*> OptimizerFor<Objective>::mergeIntoLargestNodes(std::vector<NodePtr>& nodes, const std::vector<unsigned int>& largestNodes)
{
  // Only the children of the smaller modules change parent. With new tree nodes, all leaf nodes
  // of the network would do so in each pass, however few modules it merges.
  const auto& network = m_search.activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  std::vector<InfoNode*> modules(numNodes, nullptr);

  // The children keep the order of the network: those before the largest node go in front of
  // its own, the nearest first, and those after it go behind.
  for (unsigned int i = 0; i < numNodes; ++i) {
    const unsigned int moduleIndex = network[i]->index;
    if (modules[moduleIndex] == nullptr) {
      modules[moduleIndex] = &m_tree.root().addChild(std::move(nodes[largestNodes[moduleIndex]]));
    }
    if (i > largestNodes[moduleIndex])
      modules[moduleIndex]->appendChildrenOf(*network[i]);
  }
  for (unsigned int i = numNodes; i-- > 0;) {
    const unsigned int moduleIndex = network[i]->index;
    if (i < largestNodes[moduleIndex])
      modules[moduleIndex]->prependChildrenOf(*network[i]);
  }
  return modules;
}

template <typename Objective>
void OptimizerFor<Objective>::renewLargestNodes(const std::vector<unsigned int>& largestNodes)
{
  const auto& network = m_search.activeNetwork();
  for (unsigned int i = 0; i < network.size(); ++i) {
    InfoNode* node = network[i];
    const unsigned int moduleIndex = node->index;
    if (largestNodes[moduleIndex] != i)
      continue;
    node->renew(m_moduleFlowData[moduleIndex]);
    node->index = moduleIndex;
  }
  releaseModuleFlow();
}

template <typename Objective>
void OptimizerFor<Objective>::releaseModuleFlow()
{
  // Small arrays are kept, since allocating them anew takes longer than they are worth
  constexpr std::size_t minBytesToRelease = std::size_t { 1 } << 20;
  if (m_moduleFlowData.capacity() * sizeof(ModuleFlowData) >= minBytesToRelease)
    m_moduleFlowData = std::vector<ModuleFlowData>();
}

template <typename Objective>
bool OptimizerFor<Objective>::restoreConsolidatedOptimizationPointIfNoImprovement(bool forceRestore)
{
  if (forceRestore || m_objective.getCodelength() >= m_consolidatedObjective.getCodelength() - config().minimumSingleNodeCodelengthImprovement) {
    m_objective = m_consolidatedObjective;
    return true;
  }
  return false;
}

} // namespace infomap

#endif // OPTIMIZER_CONSOLIDATION_H_
