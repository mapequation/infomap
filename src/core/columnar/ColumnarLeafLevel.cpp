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
#include "../../network/MemoryTeleportation.h"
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
      leaves.teleFlow.push_back(flow.teleportsInGroups() ? 0.0 : node.teleportFlow);
      leaves.teleWeight.push_back(flow.teleportsInGroups() ? 0.0 : node.teleportWeight);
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

  /**
   * Writes the teleportation of a memory network as if the walker had layers to teleport within, where
   * a unit can be in several and a weight can be negative.
   *
   * All flow lands by the weights of the states in layer 0. For each two physical nodes j and k where a
   * state of k remembers j, that is taken back from the states of k, and given to those that remember.
   * It is taken back in the layer of what j sends, with an entry for each state of k, or in the layer of
   * what k gets, with one for each state of j, whichever has fewer. For a node k that most nodes are
   * remembered in, it takes fewer entries to list those that are not, and leave k out of layer 0.
   */
  class MemoryTeleportationInLayers {
  public:
    using Parts = MemoryTeleportation::Parts;

    MemoryTeleportationInLayers(ColumnarLevel& units, const MemoryTeleportation& teleportation)
        : m_units(units), m_teleportation(teleportation), m_numStates(teleportation.numPhysicalNodes(), 0)
    {
      for (const auto& state : teleportation.states())
        ++m_numStates[state.physicalNode];
      const std::size_t numNodes = m_numStates.size();
      m_listsOthers.reserve(numNodes);
      for (unsigned int node = 0; node < numNodes; ++node) {
        std::size_t numToTakeBack = 0;
        std::size_t numOthers = numNodes;
        for (const unsigned int source : teleportation.rememberedBy(node)) {
          numToTakeBack += std::min(m_numStates[source], m_numStates[node]);
          --numOthers;
        }
        m_listsOthers.push_back(numOthers * m_numStates[node] < numToTakeBack);
      }
      m_units.layerStart.push_back(0);
    }

    // Add the next unit, by its parts in any order
    void addUnit(const Parts& parts)
    {
      m_layers.clear();
      m_layers[0];
      for (const auto& part : parts) {
        const unsigned int node = part.physicalNode;
        m_layers[0].teleportFlow += part.flow;
        m_layers[sentFrom(node)].teleportFlow += part.flow;
        m_layers[sentFrom(node)].teleportWeight += part.memory;
        if (part.flow != 0.0) {
          for (const unsigned int target : m_teleportation.remembering(node)) {
            if (!m_listsOthers[target] && !isTakenBackWhereSent(node, target))
              m_layers[takenBackIn(target)].teleportFlow += part.flow;
          }
        }
        if (part.weight != 0.0)
          addWeight(node, part.weight);
      }
      for (const auto& layer : m_layers) {
        if (layer.first == 0 || layer.second.teleportFlow != 0.0 || layer.second.teleportWeight != 0.0)
          addLayer(m_units, layer.first, layer.second.teleportFlow, layer.second.teleportWeight);
      }
      m_units.layerStart.push_back(static_cast<int>(m_units.layerId.size()));
    }

  private:
    int sentFrom(unsigned int node) const { return static_cast<int>(1 + node); }
    int takenBackIn(unsigned int node) const { return static_cast<int>(1 + m_numStates.size() + node); }
    bool isTakenBackWhereSent(unsigned int source, unsigned int target) const { return m_numStates[target] <= m_numStates[source]; }

    void addWeight(unsigned int node, double weight)
    {
      const auto remembered = m_teleportation.rememberedBy(node);
      if (m_listsOthers[node]) {
        auto next = remembered.begin(); // In ascending order
        for (unsigned int source = 0; source < m_numStates.size(); ++source) {
          if (next != remembered.end() && *next == source)
            ++next;
          else
            m_layers[sentFrom(source)].teleportWeight += weight;
        }
        return;
      }
      m_layers[0].teleportWeight += weight;
      bool isTakenBackHere = false; // From all that it is not taken back from where they send it
      for (const unsigned int source : remembered) {
        if (isTakenBackWhereSent(source, node))
          m_layers[sentFrom(source)].teleportWeight -= weight;
        else
          isTakenBackHere = true;
      }
      if (isTakenBackHere)
        m_layers[takenBackIn(node)].teleportWeight -= weight;
    }

    ColumnarLevel& m_units;
    const MemoryTeleportation& m_teleportation;
    std::vector<std::size_t> m_numStates; // of each physical node
    std::vector<bool> m_listsOthers;
    std::map<int, TeleportFlow> m_layers; // of a unit
  };

  // With regularized multilayer flow the walker teleports within its layer. Then every node gets
  // its layer, also one that does not teleport: its module is still charged for teleporting to it.
  void addLayerTeleportation(ColumnarLevel& leaves, const StateNetwork& network, const NetworkFlow& flow)
  {
    const auto& nodes = network.nodes();
    const bool teleports = std::any_of(flow.nodes.begin(), flow.nodes.end(), [](const auto& node) { return node.teleportFlow > 0; });
    if (!flow.teleportsInGroups() || !teleports)
      return;

    if (flow.memoryTeleportation != nullptr) {
      const MemoryTeleportation& teleportation = *flow.memoryTeleportation;
      MemoryTeleportationInLayers layers(leaves, teleportation);
      MemoryTeleportation::Parts parts;
      for (unsigned int state = 0; state < nodes.size(); ++state) {
        parts.clear();
        teleportation.addParts(state, parts);
        layers.addUnit(parts);
      }
      return;
    }

    std::vector<unsigned int> layerIds;
    layerIds.reserve(nodes.size());
    for (const auto& idAndNode : nodes)
      layerIds.push_back(idAndNode.second.layerId);
    const auto numberOf = numberLayers(layerIds);

    leaves.layerStart.push_back(0);
    for (std::size_t i = 0; i < layerIds.size(); ++i) {
      addLayer(leaves, numberOf.at(layerIds[i]), flow.nodes[i].teleportFlow, flow.nodes[i].teleportWeight);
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
    if (tree.leafData().memoryTeleportation() != nullptr) {
      MemoryTeleportationInLayers layers(leaves, *tree.leafData().memoryTeleportation());
      MemoryTeleportation::Parts parts;
      for (const InfoNode* leaf : tree.leafNodes()) {
        parts.clear();
        tree.addTeleportParts(*leaf, parts);
        layers.addUnit(parts);
      }
      return;
    }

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
  if (config.isRegularizedMultilayerFlow() || config.isRegularizedMemoryFlow())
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
