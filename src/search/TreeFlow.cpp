/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "TreeFlow.h"
#include "PartitionSearch.h"
#include "../utils/Console.h"

#include <cmath>
#include <map>
#include <unordered_map>

namespace infomap {

namespace {
  void addFlowOfOutEdges(PartitionSearch& search, InfoNode& node, PartitionSearch::EdgeScratch& edgeScratch)
  {
    if (search.getConfig().isUndirectedClustering()) {
      // Half of the flow goes in each direction
      for (const InfoEdge& edge : search.outEdges(node, edgeScratch)) {
        const double halfFlow = edge.flow / 2;
        node.data.exitFlow += halfFlow;
        edge.neighbour->data.exitFlow += halfFlow;
        node.data.enterFlow += halfFlow;
        edge.neighbour->data.enterFlow += halfFlow;
      }
    } else {
      for (const InfoEdge& edge : search.outEdges(node, edgeScratch)) {
        node.data.exitFlow += edge.flow;
        edge.neighbour->data.enterFlow += edge.flow;
      }
    }
  }

  // The enter and exit flow are the flow on the links plus the teleportation to and from other
  // nodes, as aggregateFlow() and the optimizer price them. The node flow less the teleportation
  // to the node itself is the same only when the node flow is the walk's own, and not with node
  // weights as flow or with another Markov time than 1.
  void initRegularizedEnterExitFlow(PartitionSearch& search)
  {
    // Regularized multilayer flow teleports within a layer, so the flow that enters a node by
    // teleportation comes from the other nodes in its layer
    std::map<unsigned int, double> layerTeleportFlow;
    for (const InfoNode* node : search.leafNodes()) {
      for (const auto& layerData : node->layerTeleFlowData())
        layerTeleportFlow[layerData.layerId] += layerData.teleportFlow;
    }
    const double sumTeleportFlow = search.root().data.teleportFlow;
    PartitionSearch::EdgeScratch edgeScratch;
    for (InfoNode* n : search.leafNodes()) {
      InfoNode& node = *n;
      addFlowOfOutEdges(search, node, edgeScratch);
      node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
      node.data.enterFlow += (sumTeleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
      for (const auto& layerData : node.layerTeleFlowData()) {
        node.data.exitFlow += layerData.teleportFlow * (1.0 - layerData.teleportWeight);
        node.data.enterFlow += (layerTeleportFlow[layerData.layerId] - layerData.teleportFlow) * layerData.teleportWeight;
      }
    }
  }

  void aggregateNodeFlow(PartitionSearch& search)
  {
    for (InfoNode& node : search.root().infomapTree()) {
      if (!node.isLeaf())
        node.data = {};
    }
    for (auto it = search.root().begin_post_depth_first(); !it.isEnd(); ++it) {
      InfoNode& node = *it;
      if (!node.isRoot()) {
        node.parent()->data.flow += node.data.flow;
        node.parent()->data.teleportFlow += node.data.teleportFlow;
        node.parent()->data.teleportWeight += node.data.teleportWeight;
      }
      if (!node.isLeaf())
        node.index = it.depth(); // For aggregateLinkFlow()
    }
  }

  void aggregateLinkFlow(PartitionSearch& search)
  {
    const bool isUndirected = search.getConfig().isUndirectedClustering();
    PartitionSearch::EdgeScratch edgeScratch;
    for (InfoNode* leafNode : search.leafNodes()) {
      for (const InfoEdge& edge : search.outEdges(*leafNode, edgeScratch)) {
        const double exitFlow = isUndirected ? edge.flow / 2 : edge.flow;
        const double returnFlow = isUndirected ? edge.flow / 2 : 0.0;
        const auto leave = [&](InfoNode*& module) {
          module->data.exitFlow += exitFlow;
          module->data.enterFlow += returnFlow;
          module = module->parent();
        };
        const auto enter = [&](InfoNode*& module) {
          module->data.enterFlow += exitFlow;
          module->data.exitFlow += returnFlow;
          module = module->parent();
        };

        // The link leaves and enters every module up to the one that holds both of its ends
        InfoNode* source = leafNode->parent();
        InfoNode* target = edge.neighbour->parent();
        while (source->index > target->index)
          leave(source);
        while (target->index > source->index)
          enter(target);
        while (source != target) {
          leave(source);
          enter(target);
        }
      }
    }
  }

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  // Regularized multilayer flow teleports within each layer, and the leaf nodes have that
  // teleportation per layer and not in teleportFlow. A module M sends T_{M,l} (W_l - W_{M,l}) out
  // of layer l and receives (T_l - T_{M,l}) W_{M,l} there, as the optimizer prices it. The module
  // keeps its sums for each layer, as consolidateModules() leaves them, for an optimizer that
  // continues from this tree.
  void aggregateLayerTeleportation(PartitionSearch& search)
  {
    std::unordered_map<InfoNode*, std::map<unsigned int, LayerTeleFlowData>> layersOfModule;
    std::map<unsigned int, LayerTeleFlowData> layers;
    for (const InfoNode* leafNode : search.leafNodes()) {
      for (const auto& layerData : leafNode->layerTeleFlowData()) {
        layers[layerData.layerId] += layerData;
        for (InfoNode* module = leafNode->parent(); module != nullptr && !module->isRoot(); module = module->parent()) {
          auto& moduleLayerData = layersOfModule[module][layerData.layerId];
          moduleLayerData.layerId = layerData.layerId;
          moduleLayerData += layerData;
        }
      }
    }
    for (const auto& moduleIt : layersOfModule) {
      InfoNode& module = *moduleIt.first;
      auto& moduleLayers = module.ensureExtras().layerTeleFlowData;
      moduleLayers.clear();
      for (const auto& layerIt : moduleIt.second) {
        const auto& inModule = layerIt.second;
        const auto& inLayer = layers[layerIt.first];
        module.data.exitFlow += inModule.teleportFlow * (inLayer.teleportWeight - inModule.teleportWeight);
        module.data.enterFlow += (inLayer.teleportFlow - inModule.teleportFlow) * inModule.teleportWeight;
        moduleLayers.push_back(inModule);
      }
    }
  }
#endif
} // namespace

void initEnterExitFlow(PartitionSearch& search)
{
  const Config& config = search.getConfig();
  for (InfoNode* node : search.leafNodes())
    node->data.enterFlow = node->data.exitFlow = 0.0;

  if (config.usesRegularizedFlow()) {
    initRegularizedEnterExitFlow(search);
    return;
  }

  // The flow calculation gives the teleportation of the nodes only under --regularized
  const double alpha = config.teleportationProbability;
  double sumDanglingFlow = 0.0;
  for (InfoNode* node : search.leafNodes()) {
    node->data.teleportFlow = node->dangling ? node->data.flow : alpha * node->data.flow;
    if (node->dangling)
      sumDanglingFlow += node->data.flow;
  }

  const double beta = 1.0 - alpha;
  const bool addTeleportation = !config.isUndirectedClustering() && config.recordsTeleportation();
  PartitionSearch::EdgeScratch edgeScratch;
  for (InfoNode* n : search.leafNodes()) {
    InfoNode& node = *n;
    addFlowOfOutEdges(search, node, edgeScratch);
    if (addTeleportation) {
      // Without the teleportation to the node itself
      const double danglingFlow = node.dangling ? node.data.flow : 0.0;
      node.data.exitFlow += (alpha * node.data.flow + beta * danglingFlow) * (1.0 - node.data.teleportWeight);
      node.data.enterFlow += (alpha * (1.0 - node.data.flow) + beta * (sumDanglingFlow - danglingFlow)) * node.data.teleportWeight;
    }
  }
}

void aggregateFlow(PartitionSearch& search)
{
  aggregateNodeFlow(search);
  if (std::abs(search.root().data.flow - 1.0) > 1e-10)
    Console::warn(1, "Aggregated flow is not exactly 1.0, but {:.10g}.", search.root().data.flow);

  aggregateLinkFlow(search);

  if (search.getConfig().recordsTeleportation()) {
    Console::detail(1, "aggregating enter/exit flow for recorded teleportation, sum teleFlow {:g}", search.root().data.teleportFlow);
    for (InfoNode& node : search.root().infomapTree()) {
      if (node.isLeaf())
        continue;
      // Without the teleportation within the module
      node.data.enterFlow += (search.root().data.teleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
      node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
    }
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  aggregateLayerTeleportation(search);
#endif
}

void resetFlowOnModules(PartitionSearch& search)
{
  for (auto& module : search.root().infomapTree()) {
    if (!module.isLeaf())
      module.data.flow = 0.0;
  }
  for (InfoNode* n : search.leafNodes()) {
    const double leafNodeFlow = n->data.flow;
    for (InfoNode* module = n->parent(); module != nullptr; module = module->parent())
      module->data.flow += leafNodeFlow;
  }
}

void useEnterFlowAsFlow(InfoNode& root)
{
  double sumFlow = 0.0;
  for (InfoNode& module : root) {
    module.data.flow = module.data.enterFlow;
    sumFlow += module.data.flow;
  }
  root.data.flow = sumFlow;
}

} // namespace infomap
