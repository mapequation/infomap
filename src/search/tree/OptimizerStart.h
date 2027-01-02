/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPTIMIZER_START_H_
#define OPTIMIZER_START_H_

#include "OptimizerFor.h"
#include "../../core/EdgeScratch.h"
#include "../../core/FlowData.h"
#include "../../objective/MapEquation.h"
#include "../../objective/MapEquationBase.h"
#include "../../utils/HugePages.h"
#include "../../utils/Log.h"
#if INFOMAP_CHECK_INVARIANTS
#include "../../utils/InfomapError.h"
#include "../../utils/format.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace infomap {

template <typename Objective>
void OptimizerFor<Objective>::initPartition()
{
  const auto& network = m_search.activeNetwork();
  Log::print(4, "Optimizer::initPartition() with {} nodes...\n", network.size());

  const auto numNodes = static_cast<unsigned int>(network.size());
  reserveModuleFlow();
  m_moduleFlowData.resize(numNodes);
  m_moduleMembers.assign(numNodes, 1);
  m_emptyModules.clear();
  m_emptyModules.reserve(numNodes);
  for (unsigned int i = 0; i < numNodes; ++i)
    network[i]->index = i;
  initNodes();
  m_objective.initPartition(m_search.activeNetwork(), m_moduleFlowData);
  initLayers();
#if INFOMAP_CHECK_INVARIANTS
  observePartition();
#endif
}

template <typename Objective>
void OptimizerFor<Objective>::initLayers()
{
  m_nodeLayer.clear();
  m_moduleLayer.clear();
  if (!m_tree.isWithinLayers())
    return;
  const auto& network = m_search.activeNetwork();
  m_nodeLayer.reserve(network.size());
  for (const InfoNode* node : network) {
    // All the leaf nodes of a module are in the same layer
    while (node->firstChild() != nullptr)
      node = node->firstChild();
    m_nodeLayer.push_back(m_tree.leafIds().layerId(node->number));
  }
  // Each module starts with its only node
  m_moduleLayer = m_nodeLayer;
}

template <typename Objective>
void OptimizerFor<Objective>::reserveModuleFlow()
{
  const auto numNodes = m_search.activeNetwork().size();
  m_moduleFlowData.reserve(numNodes);
  adviseHugePages(m_moduleFlowData.data(), numNodes * sizeof(ModuleFlowData));
}

template <typename Objective>
void OptimizerFor<Objective>::initNodes()
{
  const auto& network = m_search.activeNetwork();
  m_nodes.module.resize(network.size());
  m_nodes.dirty.assign(network.size(), 1);
  m_nodes.areSideBySide = !network.empty();
  for (std::size_t i = 0; i < network.size(); ++i) {
    m_nodes.module[i] = network[i]->index;
    m_nodes.areSideBySide = m_nodes.areSideBySide && network[i] == network[0] + i;
  }
}

template <typename Objective>
void OptimizerFor<Objective>::initPartitionFrom(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow)
{
  // Nodes without stored links are left to the slower way. The searches within their modules store
  // the links, but start in the same way: the other sums the flow in another order, and rounds it
  // differently.
  if (m_objective.startsFromModules() && !m_tree.isFromFactoredLinks()) {
#if INFOMAP_CHECK_INVARIANTS
    initPartition();
    moveActiveNodesToPredefinedModules(modules);
    const auto expectedFlow = m_moduleFlowData;
    const double expectedCodelength = m_objective.getCodelength();
#endif
    initPartitionFromModules(modules, moduleFlow);
#if INFOMAP_CHECK_INVARIANTS
    checkStartFromModules(expectedFlow, expectedCodelength);
#endif
  } else {
    initPartition();
    moveActiveNodesToPredefinedModules(modules);
  }
}

template <typename Objective>
void OptimizerFor<Objective>::initPartitionFromModules(const std::vector<unsigned int>& modules, const std::vector<FlowData>& moduleFlow)
{
  const auto& network = m_search.activeNetwork();
  const auto numNodes = static_cast<unsigned int>(network.size());
  if (modules.size() != numNodes)
    throw std::length_error("Size of predefined modules differ from size of active network.");

  m_moduleMembers.assign(numNodes, 0);
  for (unsigned int i = 0; i < numNodes; ++i) {
    network[i]->index = modules[i];
    ++m_moduleMembers[modules[i]];
  }
  relistEmptyModules();
  initNodes();

  reserveModuleFlow();
  m_moduleFlowData.clear();
  for (const auto& flow : moduleFlow)
    m_moduleFlowData.emplace_back(flow);
  m_moduleFlowData.resize(numNodes);
  if (moduleFlow.empty())
    sumModuleFlow();
  m_objective.initPartitionFromModules(m_search.activeNetwork(), m_moduleFlowData, numActiveModules());
#if INFOMAP_CHECK_INVARIANTS
  observePartition();
#endif
}

template <typename Objective>
void OptimizerFor<Objective>::sumModuleFlow()
{
  const auto& network = m_search.activeNetwork();
  for (const auto* node : network) {
    auto& module = m_moduleFlowData[node->index];
    module.flow += node->data.flow;
    module.enterFlow += node->data.enterFlow;
    module.exitFlow += node->data.exitFlow;
    if (m_objective.usesTeleportFlow())
      module += m_tree.moduleTree().teleportFlow(*node);
  }

  // The nodes also have flow to and from nodes outside the active network, so take away what
  // goes on within the modules instead of adding up what goes between them. An undirected
  // link has half its flow in each direction at both ends.
  const bool countsTeleportation = m_objective.countsTeleportation();
  EdgeScratch edgeScratch;
  for (auto* node : network) {
    double flowWithin = 0.0;
    for (const auto& e : m_tree.outEdges(*node, edgeScratch)) {
      if (m_nodes.module[e.neighbour] == node->index)
        flowWithin += e.flow();
    }
    auto& module = m_moduleFlowData[node->index];
    if (countsTeleportation) {
      const TeleportFlow teleport = m_tree.moduleTree().teleportFlow(*node);
      flowWithin += teleport.teleportFlow * (module.teleportWeight - teleport.teleportWeight);
    }
    module.enterFlow -= flowWithin;
    module.exitFlow -= flowWithin;
  }
  for (auto& module : m_moduleFlowData)
    module.updateTerms();
}

template <typename Objective>
void OptimizerFor<Objective>::relistEmptyModules()
{
  m_emptyModules.clear();
  for (unsigned int moduleIndex = 0; moduleIndex < m_moduleMembers.size(); ++moduleIndex) {
    if (m_moduleMembers[moduleIndex] == 0)
      m_emptyModules.push_back(moduleIndex);
  }
}

template <typename Objective>
void OptimizerFor<Objective>::releaseSearchBuffers()
{
  // Assigning an empty container frees the memory, which clear() does not
  m_moduleFlowData = decltype(m_moduleFlowData)();
  m_moduleMembers = decltype(m_moduleMembers)();
  m_emptyModules = decltype(m_emptyModules)();
  m_noiseModules = decltype(m_noiseModules)();
  m_nodes = decltype(m_nodes)();
  m_nodeLayer = decltype(m_nodeLayer)();
  m_moduleLayer = decltype(m_moduleLayer)();
  m_visits = decltype(m_visits)();
  m_deltaFlow = decltype(m_deltaFlow)();
  m_moveBounds = decltype(m_moveBounds)();
  m_outEdgeScratch = decltype(m_outEdgeScratch)();
  m_inEdgeScratch = decltype(m_inEdgeScratch)();
  m_movedOutEdgeScratch = decltype(m_movedOutEdgeScratch)();
  m_movedInEdgeScratch = decltype(m_movedInEdgeScratch)();
  m_threadScratch = decltype(m_threadScratch)();
  m_proposals = decltype(m_proposals)();
  m_randomMoveTargets = decltype(m_randomMoveTargets)();
  m_randomMoveTargetOffsets = decltype(m_randomMoveTargetOffsets)();
  m_movedNodes = decltype(m_movedNodes)();
  m_moduleTouchedSweep = decltype(m_moduleTouchedSweep)();
}

template <typename Objective>
void OptimizerFor<Objective>::setNodesToVisit(const std::vector<bool>& toVisit)
{
  std::copy_n(toVisit.begin(), m_nodes.dirty.size(), m_nodes.dirty.begin());
}

template <typename Objective>
std::vector<bool> OptimizerFor<Objective>::nodesToVisit() const
{
  return { m_nodes.dirty.begin(), m_nodes.dirty.end() };
}

#if INFOMAP_CHECK_INVARIANTS
template <typename Objective>
void OptimizerFor<Objective>::checkStartFromModules(const std::vector<ModuleFlowData>& expectedFlow, double expectedCodelength) const
{
  // The running sums of the moves round off with the codelength and the flow
  const double tolerance = 1e-9 * std::max({ 1.0, std::abs(expectedCodelength), m_tree.rateScale() });
  const auto differs = [tolerance](double a, double b) { return std::abs(a - b) > tolerance; };
  if (differs(m_objective.getCodelength(), expectedCodelength))
    throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("Starting from modules gives codelength {}, but moving the nodes there gives {}"), m_objective.getCodelength(), expectedCodelength));
  for (std::size_t i = 0; i < expectedFlow.size(); ++i) {
    const auto& flow = m_moduleFlowData[i];
    const auto& expected = expectedFlow[i];
    if (differs(flow.flow, expected.flow) || differs(flow.enterFlow, expected.enterFlow) || differs(flow.exitFlow, expected.exitFlow))
      throw InfomapError(ExitCode::InternalError, fmt::format(FMT_STRING("Starting from modules gives module {} flow {}, enter flow {} and exit flow {}, but moving the nodes there gives {}, {} and {}"), i, flow.flow, flow.enterFlow, flow.exitFlow, expected.flow, expected.enterFlow, expected.exitFlow));
  }
}
#endif

} // namespace infomap

#endif // OPTIMIZER_START_H_
