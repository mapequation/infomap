/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "TreeFlow.h"
#include "PartitionTree.h"
#include "../config/Config.h"
#include "../core/EdgeScratch.h"
#include "../core/FlowData.h"
#include "../core/InfoEdge.h"
#include "../network/MemoryTeleportation.h"
#include "../utils/Console.h"

#include <cmath>
#include <map>
#include <unordered_map>

namespace infomap {

namespace {
  void aggregateNodeFlow(PartitionTree& tree)
  {
    for (InfoNode& module : tree.root().modules())
      module.data = {};
    const auto nodes = tree.root().postOrder();
    for (auto it = nodes.begin(); it != nodes.end(); ++it) {
      InfoNode& node = *it;
      if (!node.isRoot())
        node.parent()->data.flow += node.data.flow;
      if (!node.isLeaf())
        node.index = it.depth(); // For aggregateLinkFlow()
    }
  }

  void aggregateLinkFlow(PartitionTree& tree)
  {
    const bool isUndirected = tree.config().isUndirectedClustering();
    EdgeScratch edgeScratch;
    for (InfoNode* leafNode : tree.leafNodes()) {
      for (const InfoEdge& edge : tree.outEdges(*leafNode, edgeScratch)) {
        const double exitFlow = isUndirected ? edge.flow() / 2 : edge.flow();
        const double returnFlow = isUndirected ? edge.flow() / 2 : 0.0;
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
        InfoNode* target = tree.leafNodes()[edge.neighbour]->parent();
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
  void aggregateLayerTeleportation(PartitionTree& tree)
  {
    std::unordered_map<InfoNode*, std::map<unsigned int, LayerTeleFlowData>> layersOfModule;
    std::map<unsigned int, LayerTeleFlowData> layers;
    for (const InfoNode* leafNode : tree.leafNodes()) {
      for (const auto& layerData : tree.moduleTree().extras(*leafNode).layerTeleFlowData) {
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

  // The same for the teleportation of a memory network, which lands by what the states remember
  void aggregateMemoryTeleportation(PartitionTree& tree)
  {
    const auto& teleportation = tree.moduleTree().leafData().memoryTeleportation();
    if (teleportation == nullptr)
      return;
    MemoryTeleportation::Parts parts;
    for (InfoNode& module : tree.root().postOrder()) {
      if (module.isLeaf() || module.isRoot())
        continue;
      parts.clear();
      for (const InfoNode& child : module)
        tree.moduleTree().addTeleportParts(child, parts);
      MemoryTeleportation::sumParts(parts);
      teleportation->addEnterExitFlow(parts, module.data.enterFlow, module.data.exitFlow);
      module.ensureExtras().teleportParts = parts;
    }
  }
#endif
} // namespace

void aggregateFlow(PartitionTree& tree)
{
  aggregateNodeFlow(tree);
  sumTeleportFlow(tree);
  if (std::abs(tree.root().data.flow - 1.0) > 1e-10)
    Console::warn(1, "Aggregated flow is not exactly 1.0, but {:.10g}.", tree.root().data.flow);

  aggregateLinkFlow(tree);

  if (tree.config().recordsTeleportation()) {
    Console::detail(1, "aggregating enter/exit flow for recorded teleportation, sum teleFlow {:g}", tree.root().teleport().teleportFlow);
    for (InfoNode& module : tree.root().modules()) {
      // Without the teleportation within the module
      module.data.enterFlow += (tree.root().teleport().teleportFlow - module.teleport().teleportFlow) * module.teleport().teleportWeight;
      module.data.exitFlow += module.teleport().teleportFlow * (1.0 - module.teleport().teleportWeight);
    }
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  aggregateLayerTeleportation(tree);
  aggregateMemoryTeleportation(tree);
#endif
}

void sumTeleportFlow(PartitionTree& tree)
{
  for (InfoNode& module : tree.root().modules())
    module.ensureTeleport() = {};
  for (InfoNode& node : tree.root().postOrder()) {
    if (!node.isRoot())
      node.parent()->ensureTeleport() += tree.moduleTree().teleportFlow(node);
  }
}

void resetFlowOnModules(PartitionTree& tree)
{
  for (InfoNode& module : tree.root().modules())
    module.data.flow = 0.0;
  for (InfoNode* n : tree.leafNodes()) {
    const double leafNodeFlow = n->data.flow;
    for (InfoNode* module = n->parent(); module != nullptr; module = module->parent())
      module->data.flow += leafNodeFlow;
  }
}

} // namespace infomap
