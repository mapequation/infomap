/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ResultTables.h"
#include "../core/iterators/InfomapIterator.h"
#include "../io/PartitionResult.h"
#include "../network/StateNetwork.h"

#include <stdexcept>

namespace infomap {

namespace {

  template <typename Iterator>
  NodeData leafTable(Iterator it)
  {
    NodeData table;
    for (; !it.isEnd(); ++it) {
      const InfoNode& node = *it;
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

NodeData nodeTable(const PartitionResult& result, int level, bool states)
{
  if (result.config().haveMemory() && !states)
    return leafTable(InfomapIteratorPhysical(&result.root(), level));
  return leafTable(InfomapLeafIterator(&result.root(), level));
}

std::map<unsigned int, unsigned int> modulesByNode(const PartitionResult& result, int level, bool states)
{
  if (result.config().haveMemory() && !states)
    throw std::runtime_error("Cannot get modules on higher-order network without states.");
  std::map<unsigned int, unsigned int> modules;
  for (InfomapIterator it(&result.root(), level); !it.isEnd(); ++it) {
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
  const auto maxDepth = static_cast<int>(result.partition.maxTreeDepth());
  for (int level = 1; level < maxDepth; ++level) {
    for (InfomapLeafIterator it(&result.root(), level); !it.isEnd(); ++it)
      modules[states ? it->stateId : it->physicalId].push_back(it.moduleId());
  }
  return modules;
}

std::map<std::pair<unsigned int, unsigned int>, double> linkValues(const StateNetwork& network, bool flow)
{
  std::map<std::pair<unsigned int, unsigned int>, double> links;
  network.forEachLink([&](unsigned int source, unsigned int target, double weight, double linkFlow) {
    links[{ network.nodeId(source), network.nodeId(target) }] = flow ? linkFlow : weight;
  });
  return links;
}

std::vector<LinkResult> linkTable(const StateNetwork& network)
{
  std::vector<LinkResult> links;
  links.reserve(network.numLinks());
  network.forEachLink([&](unsigned int source, unsigned int target, double weight, double flow) {
    links.emplace_back(network.nodeId(source), network.nodeId(target), weight, flow);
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
