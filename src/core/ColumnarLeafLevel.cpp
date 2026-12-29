/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarLeafLevel.h"
#include "InfoNode.h"
#include "../config/Config.h"
#include "../network/StateNetwork.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <numeric>
#include <unordered_map>

namespace infomap {

namespace {

  void addNodes(ColumnarLevel& leaves, const StateNetwork& network, bool recordsTeleportation)
  {
    const std::size_t numNodes = network.numNodes();
    for (auto* column : { &leaves.flow, &leaves.enter, &leaves.exit })
      column->reserve(numNodes);
    if (recordsTeleportation) {
      leaves.teleFlow.reserve(numNodes);
      leaves.teleWeight.reserve(numNodes);
    }
    for (const auto& idAndNode : network.nodes()) {
      const auto& node = idAndNode.second;
      leaves.flow.push_back(node.flow);
      leaves.enter.push_back(node.enterFlow); // With the recorded teleportation
      leaves.exit.push_back(node.exitFlow);
      if (!recordsTeleportation)
        continue;
      leaves.teleFlow.push_back(node.teleportsWithinLayer ? 0.0 : node.teleFlow);
      leaves.teleWeight.push_back(node.teleportsWithinLayer ? 0.0 : node.teleportWeight);
    }
  }

  // Numbers from 0 for the ids of the layers, in the order of the ids
  template <typename LayerIds>
  std::map<unsigned int, int> numberLayers(const LayerIds& layerIds)
  {
    std::map<unsigned int, int> numberOf;
    for (const unsigned int layerId : layerIds)
      numberOf.emplace(layerId, 0);
    int number = 0;
    for (auto& layer : numberOf)
      layer.second = number++;
    return numberOf;
  }

  void addLayer(ColumnarLevel& leaves, int layer, double teleFlow, double teleWeight)
  {
    leaves.layerId.push_back(layer);
    leaves.layerTeleFlow.push_back(teleFlow);
    leaves.layerTeleWeight.push_back(teleWeight);
  }

  // With regularized multilayer flow the walker teleports within its layer. Then every node gets
  // its layer, also one that does not teleport: its module is still charged for teleporting to it.
  void addLayerTeleportation(ColumnarLevel& leaves, const StateNetwork& network)
  {
    const auto& nodes = network.nodes();
    const bool teleports = std::any_of(nodes.begin(), nodes.end(), [](const auto& idAndNode) {
      return idAndNode.second.teleportsWithinLayer && idAndNode.second.teleFlow > 0;
    });
    if (!teleports)
      return;

    std::vector<unsigned int> layerIds;
    layerIds.reserve(nodes.size());
    for (const auto& idAndNode : nodes)
      layerIds.push_back(idAndNode.second.layerId);
    const auto numberOf = numberLayers(layerIds);

    leaves.layerStart.push_back(0);
    for (const auto& idAndNode : nodes) {
      const auto& node = idAndNode.second;
      addLayer(leaves, numberOf.at(node.layerId), node.teleFlow, node.teleportWeight);
      leaves.layerStart.push_back(static_cast<int>(leaves.layerId.size()));
    }
  }

  void addLinks(ColumnarLevel& leaves, const StateNetwork& network, bool withIncomingLinks)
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
    IdVector<int> next(leaves.outStart.begin(), leaves.outStart.end() - 1);
    network.forEachCodedLink([&](unsigned int source, unsigned int target, double flow) {
      if (source == target)
        return;
      const int link = next[source]++;
      leaves.outTarget[link] = static_cast<int>(target);
      leaves.outFlow[link] = flow;
    });
    if (withIncomingLinks)
      leaves.fillIncomingLinks();
  }

  void addNodes(ColumnarLevel& leaves, const std::vector<InfoNode*>& leafNodes)
  {
    for (auto* column : { &leaves.flow, &leaves.enter, &leaves.exit, &leaves.teleFlow, &leaves.teleWeight })
      column->reserve(leafNodes.size());
    for (const InfoNode* leaf : leafNodes) {
      leaves.flow.push_back(leaf->data.flow);
      leaves.enter.push_back(leaf->data.enterFlow);
      leaves.exit.push_back(leaf->data.exitFlow);
      leaves.teleFlow.push_back(leaf->data.teleportFlow);
      leaves.teleWeight.push_back(leaf->data.teleportWeight);
    }
  }

  void addLayerTeleportation(ColumnarLevel& leaves, const std::vector<InfoNode*>& leafNodes)
  {
    std::vector<unsigned int> layerIds;
    for (const InfoNode* leaf : leafNodes)
      for (const auto& inLayer : leaf->layerTeleFlowData())
        layerIds.push_back(inLayer.layerId);
    if (layerIds.empty())
      return;
    const auto numberOf = numberLayers(layerIds);

    leaves.layerStart.push_back(0);
    for (const InfoNode* leaf : leafNodes) {
      for (const auto& inLayer : leaf->layerTeleFlowData())
        addLayer(leaves, numberOf.at(inLayer.layerId), inLayer.teleportFlow, inLayer.teleportWeight);
      leaves.layerStart.push_back(static_cast<int>(leaves.layerId.size()));
    }
  }

  void addLinks(ColumnarLevel& leaves, const std::vector<InfoNode*>& leafNodes)
  {
    std::unordered_map<const InfoNode*, int> numberOf;
    numberOf.reserve(leafNodes.size());
    for (const InfoNode* leaf : leafNodes)
      numberOf.emplace(leaf, static_cast<int>(numberOf.size()));

    leaves.outStart.reserve(leafNodes.size() + 1);
    leaves.outStart.push_back(0);
    for (InfoNode* leaf : leafNodes) {
      for (const InfoEdge& edge : leaf->outEdges()) {
        const auto target = numberOf.find(edge.neighbour);
        if (target == numberOf.end())
          continue;
        leaves.outTarget.push_back(target->second);
        leaves.outFlow.push_back(edge.flow);
      }
      leaves.outStart.push_back(static_cast<int>(leaves.outTarget.size()));
    }
    leaves.fillIncomingLinks();
  }

} // namespace

ColumnarLevel makeColumnarLeafLevel(const StateNetwork& network, const Config& config, bool withIncomingLinks)
{
  ColumnarLevel leaves;
  leaves.n = static_cast<int>(network.numNodes());
  addNodes(leaves, network, config.recordsTeleportation());
  if (config.isRegularizedMultilayerFlow())
    addLayerTeleportation(leaves, network);
  addLinks(leaves, network, withIncomingLinks);
  return leaves;
}

ColumnarLevel makeColumnarLeafLevel(const std::vector<InfoNode*>& leafNodes)
{
  ColumnarLevel leaves;
  leaves.n = static_cast<int>(leafNodes.size());
  addNodes(leaves, leafNodes);
  addLayerTeleportation(leaves, leafNodes);
  addLinks(leaves, leafNodes);
  return leaves;
}

} // namespace infomap
