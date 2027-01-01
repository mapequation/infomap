/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ResultTables.h"
#include "../core/iterators/InfomapIterator.h"
#include "../core/iterators/leafModules.h"
#include "../output/PartitionResult.h"
#include "../flow/NetworkFlow.h"
#include "../network/StateNetwork.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace infomap {

namespace {

  template <typename Iterator>
  NodeData leafTable(Iterator it)
  {
    NodeData table;
    for (; !it.isEnd(); ++it) {
      const ResultNode& node = *it;
      if (!node.isLeaf())
        continue;
      table.node_id.push_back(node.physicalId);
      table.state_id.push_back(node.stateId);
      table.module_id.push_back(it.moduleId());
      table.flow.push_back(node.data.flow);
      table.depth.push_back(it.depth());
      table.layer_id.push_back(node.layerId);
      table.child_index.push_back(it.childIndex());
      table.modular_centrality.push_back(it.modularCentrality());
      const auto& path = it.path();
      table.path_len.push_back(static_cast<unsigned int>(path.size()));
      table.path_flat.insert(table.path_flat.end(), path.begin(), path.end());
    }
    return table;
  }

} // namespace

ResultSummary resultSummary(const PartitionResult& result)
{
  const PartitionTree& partition = result.partition;
  const StateNetwork& network = result.network;
  ResultSummary summary;
  summary.have_memory = result.config().haveMemory();
  summary.directed = !result.config().isUndirectedClustering();

  summary.codelength = partition.getHierarchicalCodelength();
  summary.index_codelength = partition.getIndexCodelengthOfTree();
  summary.module_codelength = summary.codelength - summary.index_codelength;
  summary.one_level_codelength = partition.getOneLevelCodelength();
  summary.relative_codelength_savings = partition.relativeCodelengthSavings();
  summary.entropy_rate = partition.entropyRate();
  summary.meta_codelength = partition.objective().getMetaCodelength();
  summary.meta_entropy = partition.objective().getMetaEntropy();
  summary.codelengths = result.run.codelengths;

  summary.num_levels = result.numLevels();
  summary.num_top_modules = partition.numTopModules();
  summary.num_non_trivial_top_modules = partition.countNonTrivialTopModules();
  const auto modules = result.root().modules();
  summary.num_leaf_modules = static_cast<unsigned int>(std::count_if(modules.begin(), modules.end(), [](const InfoNode& module) { return module.isLeafModule(); }));

  summary.num_nodes = network.numNodes();
  summary.num_physical_nodes = network.numPhysicalNodes();
  summary.num_links = network.numLinks();

  summary.flow_converged = result.run.flowConvergence.converged;
  summary.flow_iterations = result.run.flowConvergence.iterations;
  summary.flow_error = result.run.flowConvergence.error;

  summary.elapsed_time = result.run.elapsedTime.getElapsedTimeInSec();
  return summary;
}

double effectiveNumModules(const PartitionResult& result, int level)
{
  double sumFlowLogFlow = 0.0;
  const auto modules = result.root().modules();
  for (auto it = modules.begin(); it != modules.end(); ++it) {
    const auto depth = static_cast<int>(it.depth());
    const bool isAtLevel = level == -1 ? it->isLeafModule() : depth == level || (depth < level && it->isLeafModule());
    if (isAtLevel)
      sumFlowLogFlow += infomath::plogp(it->data.flow);
  }
  return std::exp2(-sumFlowLogFlow);
}

NodeData nodeTable(const PartitionResult& result, int level, bool states)
{
  if (result.config().haveMemory() && !states)
    return leafTable(InfomapIteratorPhysical(result.tree(), level));
  return leafTable(InfomapLeafIterator(result.tree(), level));
}

std::map<unsigned int, unsigned int> modulesByNode(const PartitionResult& result, int level, bool states)
{
  if (result.config().haveMemory() && !states)
    throw std::runtime_error("Cannot get modules on higher-order network without states.");
  std::map<unsigned int, unsigned int> modules;
  for (InfomapIterator it(result.tree(), level); !it.isEnd(); ++it) {
    if (it->isLeaf())
      modules[states ? it->stateId : it->physicalId] = it.moduleId();
  }
  return modules;
}

std::map<unsigned int, std::vector<unsigned int>> multilevelModulesByNode(const PartitionResult& result, bool states)
{
  if (result.config().haveMemory() && !states)
    throw std::runtime_error("Cannot get multilevel modules on higher-order network without states.");
  std::map<unsigned int, std::vector<unsigned int>> modules;
  if (result.numLevels() < 2)
    return modules;
  forEachLeafWithModules(result.tree(), result.numLevels() - 1, [&](const ResultNode& leafNode, const std::vector<unsigned int>& moduleIds) {
    modules[states ? leafNode.stateId : leafNode.physicalId] = moduleIds;
  });
  return modules;
}

std::map<std::pair<unsigned int, unsigned int>, double> linkValues(const StateNetwork& network)
{
  std::map<std::pair<unsigned int, unsigned int>, double> links;
  network.forEachLink([&](unsigned int source, unsigned int target, double weight) {
    links[{ network.nodeId(source), network.nodeId(target) }] = weight;
  });
  return links;
}

std::map<std::pair<unsigned int, unsigned int>, double> linkFlows(const StateNetwork& network, const NetworkFlow& flow)
{
  std::map<std::pair<unsigned int, unsigned int>, double> links;
  flow.forEachLinkFlow(network, [&](unsigned int source, unsigned int target, double linkFlow) {
    links[{ network.nodeId(source), network.nodeId(target) }] = linkFlow;
  });
  return links;
}

std::vector<LinkResult> linkTable(const StateNetwork& network, const NetworkFlow& flow)
{
  std::vector<LinkResult> links;
  links.reserve(network.numLinks());
  flow.forEachLink(network, [&](unsigned int source, unsigned int target, double weight, double linkFlow) {
    links.emplace_back(network.nodeId(source), network.nodeId(target), weight, linkFlow);
  });
  return links;
}

std::map<unsigned int, std::string> stateNodeNames(const StateNetwork& network)
{
  std::map<unsigned int, std::string> names;
  for (const auto& node : network.nodes()) {
    if (!node.second.name.empty())
      names.emplace(node.first, node.second.name);
  }
  return names;
}

} // namespace infomap
