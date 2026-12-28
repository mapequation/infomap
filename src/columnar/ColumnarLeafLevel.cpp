/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarLeafLevel.h"
#include "../config/Config.h"
#include "../network/StateNetwork.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <numeric>
#include <vector>

namespace infomap {

namespace {

  void addNodes(ColumnarLevel& leaves, const StateNetwork& network)
  {
    const std::size_t numNodes = network.numNodes();
    for (auto* column : { &leaves.flow, &leaves.enter, &leaves.exit, &leaves.teleFlow, &leaves.teleWeight })
      column->reserve(numNodes);
    for (const auto& idAndNode : network.nodes()) {
      const auto& node = idAndNode.second;
      leaves.flow.push_back(node.flow);
      leaves.enter.push_back(node.enterFlow); // total boundary rates, teleport included
      leaves.exit.push_back(node.exitFlow);
      leaves.teleFlow.push_back(node.teleportsWithinLayer ? 0.0 : node.teleFlow);
      leaves.teleWeight.push_back(node.teleportsWithinLayer ? 0.0 : node.teleportWeight);
    }
  }

  // Regularized multilayer flow teleports within the walker's layer: one per-layer teleport
  // entry per leaf (compact layer ids). All or nothing, as for the leaf nodes of the tree: a
  // node that does not teleport still pays the flow its module teleports away.
  void addLayerTeleportation(ColumnarLevel& leaves, const StateNetwork& network)
  {
    const auto& nodes = network.nodes();
    const bool teleports = std::any_of(nodes.begin(), nodes.end(), [](const auto& idAndNode) {
      return idAndNode.second.teleportsWithinLayer && idAndNode.second.teleFlow > 0;
    });
    if (!teleports)
      return;

    std::map<unsigned int, int> compactLayer;
    for (const auto& idAndNode : nodes)
      compactLayer.emplace(idAndNode.second.layerId, 0);
    int numLayers = 0;
    for (auto& layer : compactLayer)
      layer.second = numLayers++;

    for (const auto& idAndNode : nodes) {
      const auto& node = idAndNode.second;
      leaves.layerStart.push_back(static_cast<int>(leaves.layerId.size()));
      leaves.layerId.push_back(compactLayer[node.layerId]);
      leaves.layerTeleFlow.push_back(node.teleFlow);
      leaves.layerTeleWeight.push_back(node.teleportWeight);
    }
    leaves.layerStart.push_back(static_cast<int>(leaves.layerId.size()));
  }

  void addLinks(ColumnarLevel& leaves, const StateNetwork& network)
  {
    const std::size_t numNodes = network.numNodes();
    leaves.outStart.assign(numNodes + 1, 0);
    network.forEachLink([&](unsigned int source, unsigned int target, double, double) {
      if (source != target)
        ++leaves.outStart[source + 1];
    });
    std::partial_sum(leaves.outStart.begin(), leaves.outStart.end(), leaves.outStart.begin());

    leaves.outTarget.resize(leaves.outStart[numNodes]);
    leaves.outFlow.resize(leaves.outStart[numNodes]);
    std::vector<int> next(leaves.outStart.begin(), leaves.outStart.end() - 1);
    network.forEachCodedLink([&](unsigned int source, unsigned int target, double flow) {
      if (source == target)
        return;
      const int link = next[source]++;
      leaves.outTarget[link] = static_cast<int>(target);
      leaves.outFlow[link] = flow;
    });
    leaves.fillIncomingLinks();
  }

} // namespace

ColumnarLevel makeColumnarLeafLevel(const StateNetwork& network, const Config& config)
{
  ColumnarLevel leaves;
  leaves.n = static_cast<int>(network.numNodes());
  addNodes(leaves, network);
  if (config.isRegularizedMultilayerFlow())
    addLayerTeleportation(leaves, network);
  addLinks(leaves, network);
  return leaves;
}

} // namespace infomap
