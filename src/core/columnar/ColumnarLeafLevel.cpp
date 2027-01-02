/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarLeafLevel.h"
#include "../IdVector.h"
#include "../InfoEdge.h"
#include "../InfoNode.h"
#include "../ModuleTree.h"
#include "../../config/Config.h"
#include "../../flow/NetworkFlow.h"
#include "../../network/StateNetwork.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <numeric>
#include <unordered_map>
#include <vector>

namespace infomap {

namespace {

  void addNodes(ColumnarLevel& leaves, const NetworkFlow& flow)
  {
    for (auto* column : { &leaves.flow, &leaves.enter, &leaves.exit, &leaves.teleFlow, &leaves.teleWeight })
      column->reserve(flow.nodes.size());
    for (const auto& node : flow.nodes) {
      leaves.flow.push_back(node.flow);
      leaves.enter.push_back(node.enterFlow); // With the recorded teleportation
      leaves.exit.push_back(node.exitFlow);
      leaves.teleFlow.push_back(flow.canTeleportAnywhere() ? node.teleportFlow : 0.0);
      leaves.teleWeight.push_back(flow.canTeleportAnywhere() ? node.teleportWeight : 0.0);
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

  // With regularized multilayer flow the walker teleports within its layer, and with bipartite to the
  // other side. Then every node gets its layers, also one that does not teleport: its module is still
  // charged for teleporting to it.
  void addLayerTeleportation(ColumnarLevel& leaves, const StateNetwork& network, const NetworkFlow& flow)
  {
    const auto& nodes = network.nodes();
    const bool teleports = std::any_of(flow.nodes.begin(), flow.nodes.end(), [](const auto& node) { return node.teleportFlow > 0; });
    if (flow.canTeleportAnywhere() || !teleports)
      return;

    std::vector<unsigned int> layerIds;
    layerIds.reserve(nodes.size());
    std::size_t index = 0;
    for (const auto& idAndNode : nodes)
      flow.forEachTeleportLayer(network, idAndNode.second, index++, [&](unsigned int layer, double, double) { layerIds.push_back(layer); });
    const auto numberOf = numberLayers(layerIds);

    leaves.layerStart.push_back(0);
    index = 0;
    for (const auto& idAndNode : nodes) {
      flow.forEachTeleportLayer(network, idAndNode.second, index++, [&](unsigned int layer, double teleportFlow, double weight) { addLayer(leaves, numberOf.at(layer), teleportFlow, weight); });
      leaves.layerStart.push_back(static_cast<int>(leaves.layerId.size()));
    }
  }

  void addLinks(ColumnarLevel& leaves, const StateNetwork& network, const NetworkFlow& flow)
  {
    const std::size_t numNodes = network.numNodes();
    leaves.outStart.assign(numNodes + 1, 0);
    network.forEachLinkEnds([&](unsigned int source, unsigned int target) {
      if (source != target)
        ++leaves.outStart[source + 1];
    });
    std::partial_sum(leaves.outStart.begin(), leaves.outStart.end(), leaves.outStart.begin());

    leaves.outTarget.resize(leaves.outStart[numNodes]);
    leaves.outFlow.resize(leaves.outStart[numNodes]);
    IdVector<int> next(leaves.outStart.begin(), leaves.outStart.end() - 1);
    flow.forEachCodedLink(network, [&](unsigned int source, unsigned int target, double linkFlow) {
      if (source == target)
        return;
      const int link = next[source]++;
      leaves.outTarget[link] = static_cast<int>(target);
      leaves.outFlow[link] = linkFlow;
    });
    leaves.fillIncomingLinks();
  }

  void addNodes(ColumnarLevel& leaves, const ModuleTree& tree)
  {
    for (auto* column : { &leaves.flow, &leaves.enter, &leaves.exit, &leaves.teleFlow, &leaves.teleWeight })
      column->reserve(tree.leafNodes().size());
    for (const InfoNode* leaf : tree.leafNodes()) {
      leaves.flow.push_back(leaf->data.flow);
      leaves.enter.push_back(leaf->data.enterFlow);
      leaves.exit.push_back(leaf->data.exitFlow);
      leaves.teleFlow.push_back(tree.teleportFlow(*leaf).teleportFlow);
      leaves.teleWeight.push_back(tree.teleportFlow(*leaf).teleportWeight);
    }
  }

  void addLayerTeleportation(ColumnarLevel& leaves, const ModuleTree& tree)
  {
    std::vector<unsigned int> layerIds;
    for (const InfoNode* leaf : tree.leafNodes())
      for (const auto& inLayer : tree.extras(*leaf).layerTeleFlowData)
        layerIds.push_back(inLayer.layerId);
    if (layerIds.empty())
      return;
    const auto numberOf = numberLayers(layerIds);

    leaves.layerStart.push_back(0);
    for (const InfoNode* leaf : tree.leafNodes()) {
      for (const auto& inLayer : tree.extras(*leaf).layerTeleFlowData)
        addLayer(leaves, numberOf.at(inLayer.layerId), inLayer.teleportFlow, inLayer.teleportWeight);
      leaves.layerStart.push_back(static_cast<int>(leaves.layerId.size()));
    }
  }

  void addLinks(ColumnarLevel& leaves, const std::vector<InfoNode*>& leafNodes)
  {
    // The nodes can be some of those that the edges are between
    std::unordered_map<unsigned int, int> unitOf;
    unitOf.reserve(leafNodes.size());
    for (const InfoNode* leaf : leafNodes)
      unitOf.emplace(leaf->number, static_cast<int>(unitOf.size()));

    leaves.outStart.reserve(leafNodes.size() + 1);
    leaves.outStart.push_back(0);
    for (InfoNode* leaf : leafNodes) {
      for (const InfoEdge& edge : leaf->outEdges()) {
        const auto target = unitOf.find(edge.neighbour);
        if (target == unitOf.end())
          continue;
        leaves.outTarget.push_back(target->second);
        leaves.outFlow.push_back(edge.flow());
      }
      leaves.outStart.push_back(static_cast<int>(leaves.outTarget.size()));
    }
    leaves.fillIncomingLinks();
  }

} // namespace

ColumnarLevel makeColumnarLeafLevel(const StateNetwork& network, const NetworkFlow& flow, const Config& config)
{
  ColumnarLevel leaves;
  leaves.n = static_cast<int>(network.numNodes());
  addNodes(leaves, flow);
  if (config.teleportsByLayer())
    addLayerTeleportation(leaves, network, flow);
  addLinks(leaves, network, flow);
  return leaves;
}

ColumnarLevel makeColumnarLeafLevel(const ModuleTree& tree)
{
  const std::vector<InfoNode*>& leafNodes = tree.leafNodes();
  ColumnarLevel leaves;
  leaves.n = static_cast<int>(leafNodes.size());
  addNodes(leaves, tree);
  addLayerTeleportation(leaves, tree);
  addLinks(leaves, leafNodes);
  return leaves;
}

} // namespace infomap
