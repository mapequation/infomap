/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "BipartiteMapEquation.h"
#include "../core/InfoNode.h"
#include "../network/StateNetwork.h"
#include "../utils/InfomapError.h"

#include <algorithm>
#include <numeric>
#include <vector>

namespace infomap {

namespace {
  // The differences are where recorded teleportation has its flow, which undirected flow has none
  // of. They add up over the nodes of a module as that does, so the search carries them along.
  double& flowDifference(FlowData& data) { return data.teleportFlow; }
  double flowDifference(const FlowData& data) { return data.teleportFlow; }
  double& enterDifference(FlowData& data) { return data.teleportWeight; }
  double enterDifference(const FlowData& data) { return data.teleportWeight; }

} // namespace

inline double BipartiteMapEquation::plogpOfPair(double sum, double difference) const
{
  if (!m_remembersNodeTypes)
    difference = 0.0;
  return infomath::plogp((sum + difference) / 2) + infomath::plogp((sum - difference) / 2);
}

inline double BipartiteMapEquation::plogpOfFlow(const FlowData& node) const { return plogpOfPair(node.flow, flowDifference(node)); }

inline ModuleTerms BipartiteMapEquation::calcTerms(double enterFlow, double enterDifference, double flow, double flowDifference) const
{
  ModuleTerms terms;
  terms.enterLogEnter = plogpOfPair(enterFlow, enterDifference);
  terms.exitLogExit = terms.enterLogEnter;
  terms.flowLogFlow = plogpOfPair(enterFlow + flow, flowDifference - enterDifference);
  return terms;
}

inline ModuleTerms BipartiteMapEquation::calcTerms(const FlowData& module) const
{
  return calcTerms(module.enterFlow, enterDifference(module), module.flow, flowDifference(module));
}

// The same on both sides
double BipartiteMapEquation::plogpOfCodewordUse(double use) const { return 2 * infomath::plogp(use / 2); }

// Also that of the exit flow, where the two parts have changed places
double BipartiteMapEquation::plogpOfEnterFlow(const FlowData& module) const { return plogpOfPair(module.enterFlow, enterDifference(module)); }

// ===================================================
// Init
// ===================================================

void BipartiteMapEquation::checkSupported(const Config& config) const
{
  if (config.haveMetaData() || config.haveMemory() || config.isMultilayerNetwork() || !config.isUndirectedClustering())
    throw InfomapError(ExitCode::InvalidArguments, "--bipartite-map-equation requires undirected flow on a first-order network without meta data");
  if (config.columnarSearch)
    throw InfomapError(ExitCode::InvalidArguments, "--bipartite-map-equation cannot be combined with the columnar search");
}

void BipartiteMapEquation::init(const Config& config)
{
  Base::init(config);
  m_flippingRate = config.nodeTypeFlippingRate;
}

void BipartiteMapEquation::initLeafNodes(ModuleNode& root, const StateNetwork& network)
{
  double sumFlowDifference = 0.0;
  for (InfoNode& node : root) {
    const bool isOnLeftSide = node.physicalId < network.bipartiteStartId();
    const double difference = isOnLeftSide ? 1 - 2 * m_flippingRate : 2 * m_flippingRate - 1;
    flowDifference(node.data) = difference * node.data.flow;
    enterDifference(node.data) = difference * node.data.enterFlow;
    sumFlowDifference += flowDifference(node.data);
  }
  flowDifference(root.data) = sumFlowDifference;
}

void BipartiteMapEquation::useModulesAsNodes(ModuleNode& root) const
{
  Base::useModulesAsNodes(root);
  double sum = 0.0;
  for (InfoNode& module : root) {
    flowDifference(module.data) = enterDifference(module.data);
    sum += flowDifference(module.data);
  }
  flowDifference(root.data) = sum;
}

void BipartiteMapEquation::startSimplified(ModuleNode& root)
{
  m_nodeTermWithMemory = nodeFlow_log_nodeFlow;
  m_exitTermWithMemory = exitNetworkFlow_log_exitNetworkFlow;
  m_remembersNodeTypes = false;
  initNetwork(root);
}

void BipartiteMapEquation::endSimplified()
{
  m_remembersNodeTypes = true;
  nodeFlow_log_nodeFlow = m_nodeTermWithMemory;
  exitNetworkFlow_log_exitNetworkFlow = m_exitTermWithMemory;
}

void BipartiteMapEquation::initNetwork(ModuleNode& root)
{
  nodeFlow_log_nodeFlow = std::accumulate(root.begin(), root.end(), 0.0, [this](double sum, const InfoNode& node) { return sum + plogpOfFlow(node.data); });
  initSubNetwork(root);
}

void BipartiteMapEquation::initSubNetwork(ModuleNode& root)
{
  exitNetworkFlow = root.data.exitFlow;
  exitNetworkFlow_log_exitNetworkFlow = plogpOfEnterFlow(root.data);
}

void BipartiteMapEquation::initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  std::transform(nodes.begin(), nodes.end(), moduleFlowData.begin(), [this](const InfoNode* node) {
    ModuleFlowData module(node->data);
    module.terms = calcTerms(module);
    return module;
  });
  calculateCodelengthTerms(moduleFlowData);
  enterFlow_log_enterFlow = plogpOfCodewordUse(enterFlow);
  calculateCodelengthFromCodelengthTerms();
}

// ===================================================
// Codelength
// ===================================================

double BipartiteMapEquation::calcCodelengthOnModuleOfLeafNodes(const ModuleNode& parent) const
{
  if (parent.data.flow + parent.data.exitFlow < 1e-16)
    return 0.0;

  const ModuleTerms terms = calcTerms(parent.data);
  return std::accumulate(parent.begin(), parent.end(), terms.flowLogFlow - terms.exitLogExit, [this](double sum, const InfoNode& node) { return sum - plogpOfFlow(node.data); });
}

double BipartiteMapEquation::calcCodelengthOnModuleOfModules(const ModuleNode& parent) const
{
  double totalCodewordUse = parent.data.exitFlow;
  double sumLogTerms = plogpOfEnterFlow(parent.data);
  for (const ModuleNode& module : parent.childModules()) {
    totalCodewordUse += module.data.enterFlow;
    sumLogTerms += plogpOfEnterFlow(module.data);
  }
  if (totalCodewordUse < 1e-16)
    return 0.0;

  return plogpOfCodewordUse(totalCodewordUse) - sumLogTerms;
}

INFOMAP_HOT OldSideTerms BipartiteMapEquation::hoistOldSide(InfoNode& current, DeltaFlow& oldModuleDelta, std::vector<ModuleFlowData>& moduleFlowData)
{
  const double deltaEnterExitOld = oldModuleDelta.deltaEnter + oldModuleDelta.deltaExit;
  const ModuleFlowData& oldModule = moduleFlowData[oldModuleDelta.module];
  const FlowData& node = current.data;

  // The old module without the node
  const ModuleTerms after = calcTerms(oldModule.enterFlow - node.enterFlow + deltaEnterExitOld,
                                      enterDifference(oldModule) - enterDifference(node),
                                      oldModule.flow - node.flow,
                                      flowDifference(oldModule) - flowDifference(node));

  return { deltaEnterExitOld, node.enterFlow, node.exitFlow, node.flow, after.enterLogEnter - oldModule.terms.enterLogEnter, after.exitLogExit - oldModule.terms.exitLogExit, after.flowLogFlow - oldModule.terms.flowLogFlow, 0.0, 0.0 };
}

INFOMAP_HOT double BipartiteMapEquation::getDeltaCodelengthOnMovingNode(InfoNode& current,
                                                                        DeltaFlow& /*oldModuleDelta*/,
                                                                        const OldSideTerms& oldSide,
                                                                        DeltaFlow& newModuleDelta,
                                                                        std::vector<ModuleFlowData>& moduleFlowData,
                                                                        std::vector<unsigned int>& /*moduleMembers*/)
{
  const double deltaEnterExitNew = newModuleDelta.deltaEnter + newModuleDelta.deltaExit;
  const ModuleFlowData& newModule = moduleFlowData[newModuleDelta.module];
  const FlowData& node = current.data;

  // The new module with the node
  const ModuleTerms after = calcTerms(newModule.enterFlow + node.enterFlow - deltaEnterExitNew,
                                      enterDifference(newModule) + enterDifference(node),
                                      newModule.flow + node.flow,
                                      flowDifference(newModule) + flowDifference(node));

  const double deltaEnter = plogpOfCodewordUse(enterFlow + oldSide.deltaEnterExitOld - deltaEnterExitNew) - enterFlow_log_enterFlow;
  const double deltaEnterLogEnter = oldSide.deltaEnterLogEnter + (after.enterLogEnter - newModule.terms.enterLogEnter);
  const double deltaExitLogExit = oldSide.deltaExitLogExit + (after.exitLogExit - newModule.terms.exitLogExit);
  const double deltaFlowLogFlow = oldSide.deltaFlowLogFlow + (after.flowLogFlow - newModule.terms.flowLogFlow);

  return deltaEnter - deltaEnterLogEnter - deltaExitLogExit + deltaFlowLogFlow;
}

void BipartiteMapEquation::updateCodelengthOnMovingNode(InfoNode& current,
                                                        DeltaFlow& oldModuleDelta,
                                                        DeltaFlow& newModuleDelta,
                                                        std::vector<ModuleFlowData>& moduleFlowData,
                                                        std::vector<unsigned int>& /*moduleMembers*/)
{
  ModuleFlowData& oldModule = moduleFlowData[oldModuleDelta.module];
  ModuleFlowData& newModule = moduleFlowData[newModuleDelta.module];

  subtractTerms(oldModule, newModule);
  moveFlow(current, oldModuleDelta, newModuleDelta, oldModule, newModule);
  oldModule.terms = calcTerms(oldModule);
  newModule.terms = calcTerms(newModule);
  addTerms(oldModule, newModule);

  enterFlow_log_enterFlow = plogpOfCodewordUse(enterFlow);
  calculateCodelengthFromCodelengthTerms();
}

} // namespace infomap
