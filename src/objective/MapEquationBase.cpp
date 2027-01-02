/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MapEquationBase.h"
#include "../config/Config.h"
#include "../utils/convert.h"

#include <cstddef>
#include <numeric>
#include <ostream>
#include <vector>

namespace infomap {

void MapEquationBase::print(std::ostream& out) const
{
  out << getIndexCodelength() << " + " << getModuleCodelength() << " = " << text::toPrecision(getCodelength());
}

void MapEquationBase::init(const Config& config)
{
  recordedTeleportation = m_usesTeleportFlow = config.recordedTeleportation;
}

void MapEquationBase::useModulesAsNodes(InfoNode& root)
{
  double sumFlow = 0.0;
  for (InfoNode& module : root) {
    module.data.flow = module.data.enterFlow;
    sumFlow += module.data.flow;
  }
  root.data.flow = sumFlow;
}

void MapEquationBase::initNetwork(InfoNode& root)
{
  nodeFlow_log_nodeFlow = std::accumulate(root.begin(), root.end(), 0.0, [](double sum, const InfoNode& node) { return sum + infomath::plogp(node.data.flow); });
  initSubNetwork(root);
}

void MapEquationBase::calculateCodelengthTerms(const std::vector<ModuleFlowData>& moduleFlowData)
{
  enter_log_enter = 0.0;
  flow_log_flow = 0.0;
  exit_log_exit = 0.0;
  enterFlow = exitNetworkFlow;
  for (const auto& module : moduleFlowData) {
    flow_log_flow += module.terms.flowLogFlow;
    enter_log_enter += module.terms.enterLogEnter;
    exit_log_exit += module.terms.exitLogExit;
    enterFlow += module.enterFlow;
  }
  enterFlow_log_enterFlow = infomath::plogp(enterFlow);
}

void MapEquationBase::calculateCodelengthTerms(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  enter_log_enter = 0.0;
  flow_log_flow = 0.0;
  exit_log_exit = 0.0;
  enterFlow = 0.0;

  // For each module
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    ModuleFlowData& module = moduleFlowData[i];
    module = ModuleFlowData(flowOf(*nodes[i]));
    // own node/module codebook
    flow_log_flow += module.terms.flowLogFlow;

    // use of index codebook
    enter_log_enter += module.terms.enterLogEnter;
    exit_log_exit += module.terms.exitLogExit;
    enterFlow += module.enterFlow;
  }
  enterFlow += exitNetworkFlow;
  enterFlow_log_enterFlow = infomath::plogp(enterFlow);
}

double MapEquationBase::calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const
{
  double parentFlow = parent.data.flow;
  double parentExit = parent.data.exitFlow;
  double totalParentFlow = parentFlow + parentExit;
  if (totalParentFlow < 1e-16)
    return 0.0;

  double indexLength = std::accumulate(parent.begin(), parent.end(), 0.0, [&](double sum, const InfoNode& node) { return sum - infomath::plogp(node.data.flow / totalParentFlow); });
  indexLength -= infomath::plogp(parentExit / totalParentFlow);

  indexLength *= totalParentFlow;

  return indexLength;
}

double MapEquationBase::calcCodelengthOnModuleOfModules(const InfoNode& parent) const
{
  double parentExit = parent.data.exitFlow;

  // H(x) = -xlog(x), T = q + SUM(p), q = exitFlow, p = enterFlow
  // Normal format
  // L = q * -log(q/T) + SUM(p * -log(p/T))
  // Compact format
  // L = T * ( H(q/T) + SUM( H(p/T) ) )
  // Expanded format
  // L = q * -log(q) - q * -log(T) + SUM( p * -log(p) - p * -log(T) )
  // = T * log(T) - q*log(q) - SUM( p*log(p) )
  // = -H(T) + H(q) + SUM(H(p))
  // As T is not known, use expanded format to avoid two loops
  double sumEnter = 0.0;
  double sumEnterLogEnter = 0.0;
  for (const auto& node : parent) {
    sumEnter += node.data.enterFlow; // rate of enter to finer level
    sumEnterLogEnter += infomath::plogp(node.data.enterFlow);
  }
  // The possibilities from this module: Either exit to coarser level or enter one of its children
  double totalCodewordUse = parentExit + sumEnter;
  // Guard on the codebook's use, not the module's flow: under bipartite input the
  // feature nodes are not coded, so a module of them has no flow, yet the walker
  // still enters its children, and the search's running terms charge for that.
  if (totalCodewordUse < 1e-16)
    return 0.0;

  return infomath::plogp(totalCodewordUse) - sumEnterLogEnter - infomath::plogp(parentExit);
}

} // namespace infomap
