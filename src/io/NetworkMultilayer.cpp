/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

// The expansion of a multilayer network into a state network: the part of Network that turns
// the links entered layer by layer into links between the state nodes of the layers.

#include "Network.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  // The expansion drops a link with a weight below this
  constexpr double minExpandedWeight = 1e-16;

#if !INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  const char* regularizedMultilayerFeatureError()
  {
    return "Regularized multilayer flow requires building with FEATURES=regularized-multilayer.";
  }
#endif

  // How far from its own layer a state node may relax, in each direction. A negative limit
  // means no limit. Layer ids can have gaps, so that is the largest difference between two
  // ids and not the number of layers.
  class RelaxLimits {
  public:
    explicit RelaxLimits(const Config& config)
        : m_symmetric(config.multilayerRelaxLimit),
          m_haveDirected(config.multilayerRelaxLimitDown >= 0 || config.multilayerRelaxLimitUp >= 0),
          m_down(std::min(toLimit(config.multilayerRelaxLimit), toLimit(config.multilayerRelaxLimitDown))),
          m_up(std::min(toLimit(config.multilayerRelaxLimit), toLimit(config.multilayerRelaxLimitUp)))
    {
    }

    bool haveLimit() const { return m_haveDirected || m_symmetric >= 0; }

    // Whether a state node in layer1 may relax to layer2. A layer is always within reach
    // of itself, so the intra-layer links are kept with limit 0.
    bool allow(unsigned int layer1, unsigned int layer2) const
    {
      return layer1 >= layer2 ? layer1 - layer2 <= m_down : layer2 - layer1 <= m_up;
    }

    // The lowest layer within the limits of the given layer in either direction
    unsigned int lowestWithinReach(unsigned int layer) const
    {
      const unsigned int reach = std::max(m_down, m_up);
      return layer > reach ? layer - reach : 0;
    }

    void print() const
    {
      if (m_haveDirected) {
        Console::detail(1, "relax limit up: {}", toString(m_up));
        Console::detail(1, "relax limit down: {}", toString(m_down));
      } else if (m_symmetric >= 0) {
        Console::detail(1, "relax limit: {}", m_symmetric);
      }
    }

  private:
    static constexpr unsigned int noLimit() { return std::numeric_limits<unsigned int>::max(); }
    static unsigned int toLimit(int limit) { return limit < 0 ? noLimit() : static_cast<unsigned int>(limit); }
    static std::string toString(unsigned int limit) { return limit == noLimit() ? "no limit" : std::to_string(limit); }

    int m_symmetric;
    bool m_haveDirected;
    unsigned int m_down;
    unsigned int m_up;
  };

  constexpr unsigned int noStateId = std::numeric_limits<unsigned int>::max();

  // The links of one layer in sorted rows, by the index of the node in the layer
  struct LayerLinks {
    unsigned int layerId = 0;
    std::vector<unsigned int> nodeIds; // physical ids, ascending
    std::vector<unsigned int> offsets;
    std::vector<unsigned int> targets;
    std::vector<double> weights;
    std::vector<double> outWeights;
    std::vector<unsigned int> physIndices; // index of the physical node among those of all layers
    std::vector<unsigned int> stateIds;

    unsigned int numNodes() const { return static_cast<unsigned int>(nodeIds.size()); }
    unsigned int outDegree(unsigned int node) const { return offsets[node + 1] - offsets[node]; }
    bool hasLink(unsigned int source, unsigned int target) const
    {
      return std::binary_search(targets.begin() + offsets[source], targets.begin() + offsets[source + 1], target);
    }
  };

  // Add the opposite link of each link, summed into the link already there if any. The sums
  // are taken in the order of StateNetwork::undirectedToDirected, to give the same result.
  void addOppositeLinks(LayerLinks& links)
  {
    const unsigned int numNodes = links.numNodes();
    std::vector<unsigned int> inOffsets(numNodes + 1, 0);
    for (unsigned int s = 0; s < numNodes; ++s) {
      for (unsigned int e = links.offsets[s]; e < links.offsets[s + 1]; ++e) {
        if (links.targets[e] != s) // a self-link is directed also on undirected networks
          ++inOffsets[links.targets[e] + 1];
      }
    }
    for (unsigned int i = 0; i < numNodes; ++i)
      inOffsets[i + 1] += inOffsets[i];

    std::vector<unsigned int> inSources(inOffsets[numNodes]);
    std::vector<double> inWeights(inOffsets[numNodes]);
    std::vector<unsigned int> next(inOffsets.begin(), inOffsets.end() - 1);
    for (unsigned int s = 0; s < numNodes; ++s) {
      for (unsigned int e = links.offsets[s]; e < links.offsets[s + 1]; ++e) {
        const unsigned int t = links.targets[e];
        if (t == s)
          continue;
        inSources[next[t]] = s;
        inWeights[next[t]++] = links.weights[e];
        links.outWeights[t] += links.weights[e];
      }
    }

    std::vector<unsigned int> offsets(numNodes + 1, 0);
    std::vector<unsigned int> targets;
    std::vector<double> weights;
    targets.reserve(links.targets.size() + inSources.size());
    weights.reserve(links.targets.size() + inSources.size());
    for (unsigned int s = 0; s < numNodes; ++s) {
      unsigned int out = links.offsets[s];
      unsigned int in = inOffsets[s];
      const unsigned int outEnd = links.offsets[s + 1];
      const unsigned int inEnd = inOffsets[s + 1];
      while (out < outEnd || in < inEnd) {
        if (in == inEnd || (out < outEnd && links.targets[out] < inSources[in])) {
          targets.push_back(links.targets[out]);
          weights.push_back(links.weights[out++]);
        } else if (out == outEnd || inSources[in] < links.targets[out]) {
          targets.push_back(inSources[in]);
          weights.push_back(inWeights[in++]);
        } else {
          targets.push_back(links.targets[out]);
          weights.push_back(links.weights[out++] + inWeights[in++]);
        }
      }
      offsets[s + 1] = static_cast<unsigned int>(targets.size());
    }
    links.offsets.swap(offsets);
    links.targets.swap(targets);
    links.weights.swap(weights);
  }

  using OutLinkMap = StateNetwork::OutLinkMap;

  // The Jensen-Shannon divergence between the out-links of a physical node in two layers, given
  // their summed weights. Sets intersect to whether the node has a link to the same node in both.
  double calculateJensenShannonDivergence(bool& intersect, const OutLinkMap& outLinks1, double outWeight1, const OutLinkMap& outLinks2, double outWeight2)
  {
    intersect = false;
    double h1 = 0.0; // The entropy rate of the node in the first layer
    double h2 = 0.0; // The entropy rate of the node in the second layer
    double h12 = 0.0; // The entropy rate of the lumped node
    // Normalized weights over node in layer 1 and 2
    const double pi1 = outWeight1 / (outWeight1 + outWeight2);
    const double pi2 = outWeight2 / (outWeight1 + outWeight2);

    auto link1 = outLinks1.begin();
    auto link2 = outLinks2.begin();
    while (link1 != outLinks1.end() || link2 != outLinks2.end()) {
      const bool in1 = link1 != outLinks1.end() && (link2 == outLinks2.end() || link1->first <= link2->first);
      const bool in2 = link2 != outLinks2.end() && (link1 == outLinks1.end() || link2->first <= link1->first);
      double p12 = 0.0;
      if (in1) {
        const double p1 = link1->second.weight / outWeight1;
        h1 -= p1 * std::log2(p1);
        p12 += pi1 * link1->second.weight / outWeight1;
        ++link1;
      }
      if (in2) {
        const double p2 = link2->second.weight / outWeight2;
        h2 -= p2 * std::log2(p2);
        p12 += pi2 * link2->second.weight / outWeight2;
        ++link2;
      }
      h12 -= p12 * std::log2(p12);
      intersect = intersect || (in1 && in2);
    }

    // Rounding can take it out of its range
    const double divergence = (pi1 + pi2) * h12 - pi1 * h1 - pi2 * h2;
    if (divergence < 0.0)
      return 0.0;
    return divergence > 1.0 ? 1.0 : divergence;
  }

} // namespace

void Network::generateStateNetworkFromMultilayer()
{
#if !INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  if (m_config.regularized) {
    throw std::runtime_error(regularizedMultilayerFeatureError());
  }
#endif

  // The layer networks were entered link by link into a flat buffer. Merge their
  // parallel links into sorted rows, and count the distinct links.
  for (auto& layerIt : m_networks) {
    auto& network = layerIt.second;
    network.ensureFinalized();
    m_numIntraLayerLinks += network.m_totals.numLinks;
  }

  // As inter-layer links is directed to neighbouring nodes in target layer,
  // the symmetry is broken so we need directed links for inter-layer flow
  if (!m_networks.empty() && m_config.isUndirectedFlow()) {
    m_haveDirectedInput = true;
    // undirdir is replaced by the directed model here and warns in configureNetworkMode (#1233).
    // outdirdir and rawdir are not undirected flow and keep the intra-layer links as given.
    // Expand each undirected intra-layer link to two opposite directed links
    Console::detail(1, "expanding undirected links to directed");
  }

  m_haveSimulatedInterLayerLinks = !m_networks.empty() && m_interLinks.empty();
  // Reads the sorted rows of the layer networks as they are
  if (generateImplicitStateNetworkFromMultilayer()) {
    return;
  }

  // The expansions below read the layer networks from nested maps
  for (auto& layerIt : m_networks) {
    auto& network = layerIt.second;
    network.ensureMapBuild();
    if (m_config.isUndirectedFlow()) {
      network.undirectedToDirected();
    }
  }

  if (!m_interLinks.empty()) {
    generateStateNetworkFromMultilayerWithInterLinks();
  } else if (m_config.regularized) {
    generateStateNetworkFromMultilayerWithSimulatedInterLinksBasedOnNodeStrengthRegularized();
  } else {
    generateStateNetworkFromMultilayerWithSimulatedInterLinks();
  }

  m_networks.clear();
  m_interLinks.clear();
}

const StateNetwork::OutLinkMap* Network::intraLayerOutLinks(unsigned int layer, unsigned int physId) const
{
  const auto network = m_networks.find(layer);
  if (network == m_networks.end()) {
    return nullptr;
  }
  const auto& links = network->second.nodeLinkMap();
  const auto outLinks = links.find(physId);
  return outLinks == links.end() || outLinks->second.empty() ? nullptr : &outLinks->second;
}

void Network::spreadInterLayerLink(unsigned int stateId, unsigned int physId, unsigned int targetLayer, double weight)
{
  const auto* outLinks = intraLayerOutLinks(targetLayer, physId);
  if (outLinks == nullptr) {
    return;
  }
  const double sumOutWeight = m_networks.at(targetLayer).outWeights()[physId];
  for (const auto& outLink : *outLinks) {
    const unsigned int targetStateId = addMultilayerNode(targetLayer, outLink.first);
    addLink(stateId, targetStateId, sumOutWeight == 0.0 ? 0.0 : weight * outLink.second.weight / sumOutWeight);
    ++m_numInterLayerLinks;
  }
}

void Network::generateStateNetworkFromMultilayerWithInterLinks()
{
  Console::detail(1, "generating state network from multilayer networks with inter-layer links");
  Log(1) << std::flush;
  // First add intra-layer links
  for (const auto& layerIt : m_networks) {
    const unsigned int layer = layerIt.first;
    // Per-layer networks key links by physical node id
    for (const auto& linkIt : layerIt.second.nodeLinkMap()) {
      for (const auto& subIt : linkIt.second) {
        addMultilayerLink(layer, linkIt.first, layer, subIt.first, subIt.second.weight);
      }
    }
  }

  // An inter-layer link to a layer where the node has no intra-layer out-links is dropped.
  // Spread over those links, there is nothing to spread it over. With relax-to-self, the
  // flow relays the link's flow onward along them, and without any it would be lost.
  // The state nodes get their ids in the order they are created here.
  Console::detail(1, "connecting layers");
  for (const auto& it : m_interLinks) {
    const unsigned int layer1 = it.first.layer;
    const unsigned int physId = it.first.node;
    const unsigned int stateId1 = addMultilayerNode(layer1, physId);
    for (const auto& interLink : it.second) {
      const unsigned int layer2 = interLink.first;
      if (!m_config.multilayerRelaxToSelf) {
        spreadInterLayerLink(stateId1, physId, layer2, interLink.second);
      } else if (intraLayerOutLinks(layer2, physId) != nullptr) {
        addLink(stateId1, addMultilayerNode(layer2, physId), interLink.second);
        ++m_numInterLayerLinks;
      }
    }
  }

  if (!m_config.isUndirectedFlow()) {
    return;
  }
  // For undirected inter-layer links, expand and add in other direction too
  for (const auto& it : m_interLinks) {
    const unsigned int layer2 = it.first.layer;
    const unsigned int physId = it.first.node;
    if (intraLayerOutLinks(layer2, physId) == nullptr) {
      continue;
    }
    if (m_config.multilayerRelaxToSelf) {
      const unsigned int stateId2 = addMultilayerNode(layer2, physId);
      for (const auto& interLink : it.second) {
        addLink(addMultilayerNode(interLink.first, physId), stateId2, interLink.second);
        ++m_numInterLayerLinks;
      }
    } else {
      for (const auto& interLink : it.second) {
        spreadInterLayerLink(addMultilayerNode(interLink.first, physId), physId, layer2, interLink.second);
      }
    }
  }
}

void Network::generateStateNetworkFromMultilayerWithSimulatedInterLinks()
{
  if (m_config.multilayerRelaxByJensenShannonDivergence) {
    return generateStateNetworkFromMultilayerWithSimulatedInterLinksBasedOnLayerSimilarity();
  }
  return generateStateNetworkFromMultilayerWithSimulatedInterLinksBasedOnNodeStrength();
}

void Network::generateStateNetworkFromMultilayerWithSimulatedInterLinksBasedOnLayerSimilarity()
{
  Console::detail(1, "generating state network from multilayer networks with simulated inter-layer links based on layer similarity");
  Log(1) << std::flush;
  const double relaxRate = m_config.multilayerRelaxRate;
  const RelaxLimits relaxLimits(m_config);
  Console::detail(1, "{} networks", m_networks.size());
  Console::detail(1, "relax rate: {:g}", relaxRate);
  relaxLimits.print();
  Console::detail(1, "using Jensen-Shannon divergence");

  for (unsigned int nodeId = 0; nodeId <= m_maxNodeIdInIntraLayerNetworks; ++nodeId) {
    // Calculate Jensen-Shannon similarity between all layers such that layer1 >= layer2,
    // and then use its symmetry for layer2 > layer1. Keep only the directions within
    // the relax limits.
    std::map<unsigned int, std::map<unsigned int, double>> jsRelaxWeights;
    std::map<unsigned int, double> jsTotWeight;

    for (auto& layer1It : m_networks) {
      const unsigned int layer1 = layer1It.first;
      const auto* outLinks1 = intraLayerOutLinks(layer1, nodeId);
      // Skip dangling nodes, because they have no information to calculate similarity
      if (outLinks1 == nullptr)
        continue;
      const double outWeight1 = layer1It.second.outWeights()[nodeId];

      auto layer2It = m_networks.lower_bound(relaxLimits.lowestWithinReach(layer1));
      for (; layer2It != m_networks.end() && layer2It->first <= layer1; ++layer2It) {
        const unsigned int layer2 = layer2It->first;
        const bool down = relaxLimits.allow(layer1, layer2);
        const bool up = relaxLimits.allow(layer2, layer1);
        if (!down && !up)
          continue;
        const auto* outLinks2 = intraLayerOutLinks(layer2, nodeId);
        if (outLinks2 == nullptr)
          continue;
        const double outWeight2 = layer2It->second.outWeights()[nodeId];

        bool intersect;
        const double jsWeight = 1.0 - calculateJensenShannonDivergence(intersect, *outLinks1, outWeight1, *outLinks2, outWeight2);
        if (!intersect || !(jsWeight >= m_config.multilayerJSRelaxLimit))
          continue;
        if (down) {
          jsTotWeight[layer1] += jsWeight;
          jsRelaxWeights[layer1][layer2] = jsWeight;
        }
        if (up && layer1 != layer2) {
          jsTotWeight[layer2] += jsWeight;
          jsRelaxWeights[layer2][layer1] = jsWeight;
        }
      }
    }

    // Second loop over the pairs of layers within the relax limits
    for (const auto& layer1It : jsRelaxWeights) {
      const unsigned int layer1 = layer1It.first;
      const double outWeight1 = m_networks[layer1].outWeights()[nodeId];
      const double jsTotWeightLayer1 = jsTotWeight[layer1];

      // Create links to the nodes the node is connected to in the other layer
      for (const auto& layer2It : layer1It.second) {
        const unsigned int layer2 = layer2It.first;
        const double scale = layer2 == layer1 ? 1 : layer2It.second * relaxRate / (1.0 - relaxRate) * outWeight1 / jsTotWeightLayer1;
        for (const auto& outLink : *intraLayerOutLinks(layer2, nodeId)) {
          const double intraWeight = outLink.second.weight;
          // Add intra link weight as teleport weight to source node
          // TODO: Why, and only first intra link that sets the teleport weight?
          const unsigned int stateId1 = addMultilayerNode(layer1, nodeId, intraWeight);
          const unsigned int stateId2 = addMultilayerNode(layer2, outLink.first, 0.0);
          addLink(stateId1, stateId2, intraWeight == 0.0 ? 0.0 : scale * intraWeight);
          ++m_numInterLayerLinks;
        }
      }
    }
  }
}

bool Network::generateImplicitStateNetworkFromMultilayer()
{
  if (m_networks.empty() || !m_interLinks.empty() || m_config.regularized || m_config.multilayerRelaxByJensenShannonDivergence) {
    return false;
  }
  // The factored form holds when every state node relaxes to all layers of its physical
  // node and every link the expansion would add is kept. Anything else takes the expansion.
  const double relaxRate = m_config.multilayerRelaxRate;
  if (!(relaxRate >= 0.0 && relaxRate <= 1.0) || m_config.multilayerRelaxToSelf || m_config.weightThreshold > 0) {
    return false;
  }
  if (m_config.multilayerRelaxLimit >= 0 || m_config.multilayerRelaxLimitUp >= 0 || m_config.multilayerRelaxLimitDown >= 0) {
    return false;
  }
  // The flow is computed on the factored form for the directed model only, which is also
  // the model that undirected flow runs as on these links
  if (m_config.flowModel != FlowModel::directed && !m_config.isUndirectedFlow()) {
    return false;
  }
  // Links already on the network would have to be merged with the ones the factored form stands for
  if (m_useMapBuild || m_implicitLinks || !m_linkBuffer.empty() || !m_links.empty()) {
    return false;
  }

  // What the state nodes of a physical node have in common
  struct PhysData {
    double sumOutWeight = 0.0;
    double minWeight = std::numeric_limits<double>::infinity();
    unsigned long long outDegree = 0;
    bool targetsAdded = false;
    std::vector<std::pair<unsigned int, unsigned int>> rows; // index of layer and of node in it, by ascending layer
  };
  std::vector<PhysData> physData;
  std::unordered_map<unsigned int, unsigned int> physIndexById;
  std::vector<LayerLinks> layers;
  layers.reserve(m_networks.size());
  std::size_t numIntraLinks = 0;
  for (auto& layerIt : m_networks) {
    const auto& network = layerIt.second;
    // Only a layer entered through the flat buffer has its out-weights summed by node
    if (network.m_arrivalOutWeights.size() != network.m_nodeIds.size()) {
      return false;
    }
    const auto layerIndex = static_cast<unsigned int>(layers.size());
    layers.emplace_back();
    auto& layer = layers.back();
    layer.layerId = layerIt.first;
    layer.nodeIds = network.m_nodeIds;
    layer.offsets = network.m_links.offsets();
    layer.targets = network.m_links.targets();
    layer.weights = network.m_links.weights();
    layer.outWeights = network.m_arrivalOutWeights;
    if (m_config.isUndirectedFlow()) {
      addOppositeLinks(layer);
    }
    numIntraLinks += layer.targets.size();

    const unsigned int numNodes = layer.numNodes();
    layer.physIndices.resize(numNodes);
    for (unsigned int node = 0; node < numNodes; ++node) {
      const auto inserted = physIndexById.emplace(layer.nodeIds[node], static_cast<unsigned int>(physData.size()));
      if (inserted.second) {
        physData.emplace_back();
      }
      layer.physIndices[node] = inserted.first->second;
      if (layer.outDegree(node) == 0) {
        continue;
      }
      if (m_config.noSelfLinks && layer.hasLink(node, node)) {
        return false; // the expansion drops the self-link of the state node but keeps its relax links
      }
      auto& data = physData[inserted.first->second];
      // Summed over the layers in the order the expansion sums them
      data.sumOutWeight += layer.outWeights[node];
      data.rows.emplace_back(layerIndex, node);
      data.outDegree += layer.outDegree(node);
      for (unsigned int e = layer.offsets[node]; e < layer.offsets[node + 1]; ++e) {
        data.minWeight = std::min(data.minWeight, layer.weights[e]);
      }
    }
  }

  // The expansion drops a link that is too light
  for (const auto& layer : layers) {
    for (unsigned int node = 0; node < layer.numNodes(); ++node) {
      const auto& data = physData[layer.physIndices[node]];
      if (data.sumOutWeight <= 0) {
        continue;
      }
      const double relaxScale = relaxRate / data.sumOutWeight;
      if (relaxScale * data.minWeight >= minExpandedWeight) {
        continue;
      }
      // Without relaxation the state node keeps the links of its own layer only
      if (relaxRate > 0.0) {
        return false;
      }
      for (unsigned int e = layer.offsets[node]; e < layer.offsets[node + 1]; ++e) {
        if ((relaxScale + (1.0 - relaxRate) / layer.outWeights[node]) * layer.weights[e] < minExpandedWeight) {
          return false;
        }
      }
    }
  }

  // Each layer and physical node gets a state node of its own, unless a state node entered
  // before took its id. Without any, the factored form holds, and the memory of the layer
  // networks is free for the state network.
  const bool haveEnteredNodes = !m_nodes.empty();
  if (!haveEnteredNodes) {
    m_networks.clear();
  }

  // Create the state nodes in the order the expansion creates them, so that they get the
  // same ids: each node of each layer, followed the first time by its neighbours in all layers.
  for (auto& layer : layers) {
    layer.stateIds.assign(layer.numNodes(), noStateId);
  }
  const auto addStateNodeOf = [this](LayerLinks& layer, unsigned int node) {
    auto& stateId = layer.stateIds[node];
    if (stateId == noStateId) {
      stateId = addMultilayerNode(layer.layerId, layer.nodeIds[node]);
    }
    return stateId;
  };
  auto build = std::make_unique<ImplicitLinks::Build>();
  unsigned long long numLinks = 0;
  unsigned int numSelfLinks = 0;
  for (auto& layer : layers) {
    for (unsigned int node = 0; node < layer.numNodes(); ++node) {
      const unsigned int stateId = addStateNodeOf(layer, node);
      auto& data = physData[layer.physIndices[node]];
      if (data.sumOutWeight <= 0) {
        continue;
      }
      if (!data.targetsAdded) {
        data.targetsAdded = true;
        for (const auto& row : data.rows) {
          auto& rowLayer = layers[row.first];
          for (unsigned int e = rowLayer.offsets[row.second]; e < rowLayer.offsets[row.second + 1]; ++e) {
            addStateNodeOf(rowLayer, rowLayer.targets[e]);
          }
        }
      }

      const double relaxScale = relaxRate / data.sumOutWeight;
      const bool hasOwnLinks = layer.outDegree(node) > 0;
      const double intraScale = hasOwnLinks ? (1.0 - relaxRate) / layer.outWeights[node] : 0.0;
      if (relaxRate > 0.0) {
        numLinks += data.outDegree;
      } else if (hasOwnLinks) {
        numLinks += layer.outDegree(node);
      } else {
        continue;
      }
      if (hasOwnLinks && layer.hasLink(node, node)) {
        ++numSelfLinks;
      }
      build->nodeScales.push_back({ stateId, intraScale, relaxRate > 0.0 ? relaxScale : 0.0 });
    }
  }

  // Every state node of a layer belongs to the group of its physical node. One that is
  // entered for two layers or two physical nodes has no place in the factored form.
  build->nodeGroups.reserve(m_nodes.size());
  for (const auto& layerIt : m_layerNodeToStateId) {
    for (const auto& physAndStateId : layerIt.second) {
      build->nodeGroups.push_back({ physAndStateId.first, physAndStateId.second });
    }
  }
  if (haveEnteredNodes) {
    std::vector<unsigned int> stateIds;
    stateIds.reserve(build->nodeGroups.size());
    for (const auto& nodeGroup : build->nodeGroups) {
      stateIds.push_back(nodeGroup.id);
    }
    std::sort(stateIds.begin(), stateIds.end());
    if (std::adjacent_find(stateIds.begin(), stateIds.end()) != stateIds.end()) {
      return false;
    }
    m_networks.clear();
  }

  // Free each layer when its links are entered
  std::vector<PhysData>().swap(physData);
  build->intraLinks.reserve(numIntraLinks);
  for (auto& layer : layers) {
    for (unsigned int node = 0; node < layer.numNodes(); ++node) {
      for (unsigned int e = layer.offsets[node]; e < layer.offsets[node + 1]; ++e) {
        build->intraLinks.push_back({ layer.stateIds[node], layer.stateIds[layer.targets[e]], layer.weights[e] });
      }
    }
    layer = LayerLinks();
  }

  Console::detail(1, "keeping the simulated inter-layer links of the state network in factored form");
  Log(1) << std::flush;

  // The counts of the links the factored form stands for, as adding them one by one gives
  m_implicitLinks = std::make_shared<ImplicitLinks>();
  m_implicitLinks->build = std::move(build);
  m_implicitLinks->numLinks = numLinks;
  m_totals.numLinks = static_cast<unsigned int>(std::min<unsigned long long>(numLinks, std::numeric_limits<unsigned int>::max()));
  m_totals.numAggregatedLinks = 0;
  m_numInterLayerLinks += m_totals.numLinks;
  m_totals.numSelfLinksFound += numSelfLinks;
  m_totals.numSelfLinks = numSelfLinks;
  m_linksFinalized = false;
  // Their weights are summed where the arrays of the factored form are built
  ensureFinalized();
  return true;
}

void Network::generateStateNetworkFromMultilayerWithSimulatedInterLinksBasedOnNodeStrength()
{
  Console::detail(1, "generating state network from multilayer networks with simulated inter-layer links");
  Log(1) << std::flush;
  const double relaxRate = m_config.multilayerRelaxRate;
  const RelaxLimits relaxLimits(m_config);
  Console::detail(1, "{} networks", m_networks.size());
  Console::detail(1, "relax rate: {:g}", relaxRate);
  relaxLimits.print();

  for (auto& it1 : m_networks) {
    const unsigned int layer1 = it1.first;
    auto& network1 = it1.second;

    for (const auto& n1It : network1.nodes()) {
      const unsigned int n1 = n1It.first;
      const unsigned int stateId1 = addMultilayerNode(layer1, n1);

      double sumOutWeightAllLayers = 0.0;
      for (auto& it2 : m_networks) {
        if (relaxLimits.allow(layer1, it2.first)) {
          sumOutWeightAllLayers += it2.second.outWeights()[n1];
        }
      }
      if (sumOutWeightAllLayers <= 0) {
        continue;
      }

      for (auto& it2 : m_networks) {
        const unsigned int layer2 = it2.first;
        if (!relaxLimits.allow(layer1, layer2)) {
          continue;
        }
        const bool isIntra = layer2 == layer1;

        if (m_config.multilayerRelaxToSelf && !isIntra) {
          // Couple only to the same physical node in the target layer, carrying
          // the same per-layer relaxation mass the spread model distributes over
          // the node's neighbours there (r * s_j(n) / S_n). The home layer is
          // left to the spread model below.
          const double targetOutWeight = it2.second.outWeights()[n1];
          if (targetOutWeight <= 0) {
            continue; // n1 absent/dangling in the target layer
          }
          const double weight = relaxRate * targetOutWeight / sumOutWeightAllLayers;
          if (weight < minExpandedWeight) {
            continue;
          }
          addLink(stateId1, addMultilayerNode(layer2, n1), weight);
          ++m_numInterLayerLinks;
          continue;
        }

        const auto* outLinks = intraLayerOutLinks(layer2, n1);
        if (outLinks == nullptr) {
          continue;
        }
        double scale = relaxRate / sumOutWeightAllLayers;
        if (isIntra) {
          scale += (1.0 - relaxRate) / network1.outWeights()[n1]; // not zero, as there are out-links
        }
        for (const auto& outLink : *outLinks) {
          const unsigned int stateId2 = addMultilayerNode(layer2, outLink.first);
          const double weight = scale * outLink.second.weight;
          if (weight < minExpandedWeight) {
            continue;
          }
          addLink(stateId1, stateId2, weight);
          ++m_numInterLayerLinks;
        }
      }
    }
  }
}

void Network::generateStateNetworkFromMultilayerWithSimulatedInterLinksBasedOnNodeStrengthRegularized()
{
  Console::detail(1, "generating regularized state network from multilayer networks with simulated inter-layer links");
  Log(1) << std::flush;
  Console::detail(1, "{} networks and {} physical nodes", m_networks.size(), m_physNodes.size());
  const RelaxLimits relaxLimits(m_config);
  relaxLimits.print();
  if (relaxLimits.haveLimit()) {
    throw std::runtime_error("Relax limits not implemented for regularized flow");
  }

  // Which physical nodes each layer holds, and which layers hold each physical node.
  // With --multilayer-skip-absent-nodes a node belongs to a layer only if that layer's
  // links mention it, so the prior spans what the data shows; by default a node is
  // assumed to exist in every layer, unobserved where its links are missing. Both maps
  // stay proportional to the input: the rosters together hold one entry per (node,
  // layer) pair that the prior covers.
  std::map<unsigned int, std::vector<unsigned int>> nodesInLayer;
  std::map<unsigned int, std::vector<unsigned int>> layersOfNode;

  for (auto& it : m_networks) {
    auto layer = it.first;
    auto& roster = nodesInLayer[layer];

    if (m_config.multilayerSkipAbsentNodes) {
      std::set<unsigned int> present;
      for (const auto& outLinks : it.second.nodeLinkMap()) {
        present.insert(outLinks.first);
        for (const auto& outLink : outLinks.second) {
          present.insert(outLink.first);
        }
      }
      roster.assign(present.begin(), present.end());
    } else {
      roster.reserve(m_physNodes.size());
      for (const auto& physNodeIt : m_physNodes) {
        roster.push_back(physNodeIt.first);
      }
    }

    for (auto n : roster) {
      layersOfNode[n].push_back(layer);
    }
  }

  for (auto& it1 : m_networks) {
    auto layer1 = it1.first;
    auto& network1 = it1.second;

    // Loop over the physical nodes this layer holds, even if they lack intra links, to
    // add inter links
    for (auto n1 : nodesInLayer[layer1]) {
      unsigned int stateId1 = addMultilayerNode(layer1, n1);

      // Add intra links
      auto targetOutLinksIt = network1.nodeLinkMap().find(n1);
      if (targetOutLinksIt != network1.nodeLinkMap().end()) {
        for (auto& outLink : targetOutLinksIt->second) {
          auto& n2 = outLink.first;
          auto& linkData = outLink.second;
          double weight = linkData.weight;
          unsigned int stateId2i = addMultilayerNode(layer1, n2);

          if (weight < minExpandedWeight) {
            continue;
          }
          addLink(stateId1, stateId2i, weight);
          ++m_numIntraLayerLinks;
        }
      }

      // Add inter links. The prior couples node n1 across the L_i layers that hold it
      // with total strength ln(L_i), which is zero for a node confined to one layer:
      // nothing to spread, and the per-link weight below would divide by zero.
      const auto& layers = layersOfNode[n1];
      if (layers.size() < 2) {
        continue;
      }
      const auto numInterTargets = m_config.noSelfLinks ? layers.size() - 1 : layers.size();
      const double interLinkWeight = m_config.regularizationStrength * m_config.interRegularizationStrength * std::log(static_cast<double>(layers.size())) / static_cast<double>(numInterTargets);

      for (auto layer2 : layers) {
        if (m_config.noSelfLinks && layer1 == layer2) {
          continue;
        }

        unsigned int stateId2 = addMultilayerNode(layer2, n1);
        addLink(stateId1, stateId2, interLinkWeight);
        ++m_numInterLayerLinks;
      }
    }
  }
}

} // namespace infomap
