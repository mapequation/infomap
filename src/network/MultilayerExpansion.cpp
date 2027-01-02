/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MultilayerExpansion.h"
#include "FactoredExpansion.h"
#include "Network.h"
#include "../config/Config.h"
#include "../utils/Console.h"
#include "../utils/Log.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <ostream>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace infomap {

namespace {

  void startExpansion(const char* description)
  {
    Console::detail(1, "{}", description);
    Log(1) << std::flush;
  }

  // What the expansion reads of the settings
  auto expansionSettings(const Config& config)
  {
    return std::make_tuple(
        config.isUndirectedFlow(),
        config.noSelfLinks,
        config.weightThreshold,
        config.multilayerRelaxRate,
        config.multilayerRelaxLimit,
        config.multilayerRelaxLimitUp,
        config.multilayerRelaxLimitDown,
        config.multilayerRelaxToSelf,
        config.multilayerRelaxByJensenShannonDivergence,
        config.multilayerJSRelaxLimit,
        config.regularized,
        config.regularizationStrength,
        config.interRegularizationStrength,
        config.multilayerSkipAbsentNodes);
  }

} // namespace

bool expandAlike(const Config& a, const Config& b)
{
  return expansionSettings(a) == expansionSettings(b);
}

MultilayerExpansion::MultilayerExpansion(Network& network, MultilayerInput& input, const Config& config)
    : m_network(network), m_input(input), m_config(config), m_limits(config) {}

MultilayerExpansion::NumLinks MultilayerExpansion::expand()
{
#if !INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  if (m_config.regularized) {
    throw std::runtime_error("Regularized multilayer flow requires building with FEATURES=regularized-multilayer.");
  }
#endif
  prepareLayers();

  if (!m_input.interLinks.empty()) {
    expandGivenInterLinks();
  } else if (m_config.regularized) {
    expandRegularized();
  } else if (m_config.multilayerRelaxByJensenShannonDivergence) {
    expandByLayerSimilarity();
  } else {
    FactoredExpansion factored(m_network, m_input.layers, m_config);
    if (factored.expand()) {
      m_numLinks.interLayer += static_cast<unsigned int>(std::min<unsigned long long>(factored.numLinks(), std::numeric_limits<unsigned int>::max()));
    } else {
      expandByNodeStrength();
    }
  }

  m_input.clear();
  return m_numLinks;
}

void MultilayerExpansion::prepareLayers()
{
  // Links between layers are directed to the neighbours of a node in the other layer, so
  // the links within the layers have to be directed too
  const bool isUndirected = m_config.isUndirectedFlow();
  if (isUndirected)
    Console::detail(1, "expanding undirected links to directed");

  m_layers.reserve(m_input.layers.size());
  for (auto& layer : m_input.layers) {
    layer.second.build();
    m_numLinks.intraLayer += layer.second.rows().numLinks();
    if (isUndirected)
      layer.second = layer.second.withOppositeLinks();
    m_layers.push_back({ layer.first, &layer.second });
  }
}

std::vector<MultilayerExpansion::Layer>::const_iterator MultilayerExpansion::firstLayerFrom(unsigned int layerId) const
{
  return std::lower_bound(m_layers.begin(), m_layers.end(), layerId, [](const Layer& layer, unsigned int id) { return layer.id < id; });
}

const MultilayerExpansion::Layer* MultilayerExpansion::findLayer(unsigned int layerId) const
{
  const auto it = firstLayerFrom(layerId);
  return it != m_layers.end() && it->id == layerId ? &*it : nullptr;
}

MultilayerExpansion::OutLinks MultilayerExpansion::outLinksOf(const LayerLinks& links, unsigned int physId)
{
  const unsigned int node = links.find(physId);
  if (node == LayerLinks::noNode)
    return {};
  return { &links, links.rows().row(node) };
}

double MultilayerExpansion::outWeightOf(const LayerLinks& links, unsigned int physId)
{
  const unsigned int node = links.find(physId);
  return node == LayerLinks::noNode ? 0.0 : links.outWeight(node);
}

// --- Given links between the layers ---

void MultilayerExpansion::expandGivenInterLinks()
{
  startExpansion("generating state network from multilayer networks with inter-layer links");
  addIntraLayerLinks();

  Console::detail(1, "connecting layers");
  for (const auto& it : m_input.interLinks) {
    const LayerNode& source = it.first;
    m_network.addMultilayerNode(source); // also without a link to add
    for (const auto& link : it.second)
      addInterLayerLink(source, link.first, link.second);
  }

  if (!m_config.isUndirectedFlow())
    return;
  for (const auto& it : m_input.interLinks) {
    const LayerNode& source = it.first;
    for (const auto& link : it.second)
      addInterLayerLink({ link.first, source.node }, source.layer, link.second);
  }
}

void MultilayerExpansion::addIntraLayerLinks()
{
  for (const auto& layer : m_layers) {
    const auto& rows = layer.links->rows();
    for (unsigned int s = 0; s < layer.links->numNodes(); ++s) {
      for (const auto e : rows.row(s))
        m_network.addMultilayerLink({ layer.id, layer.links->nodeId(s) }, { layer.id, layer.links->nodeId(rows.target(e)) }, rows.weight(e));
    }
  }
}

void MultilayerExpansion::addInterLayerLink(LayerNode source, unsigned int targetLayer, double weight)
{
  // Without out-links in the target layer there is nothing to spread the link over. With
  // relax-to-self the flow would be lost there, as it follows those links onward.
  const Layer* target = findLayer(targetLayer);
  const OutLinks outLinks = target == nullptr ? OutLinks {} : outLinksOf(*target->links, source.node);
  if (outLinks.empty())
    return;

  const unsigned int sourceState = m_network.addMultilayerNode(source);
  if (m_config.multilayerRelaxToSelf) {
    addLink(sourceState, m_network.addMultilayerNode({ targetLayer, source.node }), weight);
    return;
  }
  const double sumOutWeight = outWeightOf(*target->links, source.node);
  for (const auto e : outLinks.positions) {
    const unsigned int targetState = m_network.addMultilayerNode({ targetLayer, outLinks.targetId(e) });
    addLink(sourceState, targetState, sumOutWeight == 0.0 ? 0.0 : weight * outLinks.weight(e) / sumOutWeight);
  }
}

void MultilayerExpansion::addLink(unsigned int sourceState, unsigned int targetState, double weight)
{
  m_network.addLink(sourceState, targetState, weight);
  ++m_numLinks.interLayer;
}

// --- Links between the layers simulated from the out-weights of the node in each layer ---

void MultilayerExpansion::expandByNodeStrength()
{
  startExpansion("generating state network from multilayer networks with simulated inter-layer links");
  printRelaxation();
  for (const auto& layer : m_layers) {
    for (unsigned int node = 0; node < layer.links->numNodes(); ++node)
      relaxStateNode(layer, node);
  }
}

void MultilayerExpansion::relaxStateNode(const Layer& layer, unsigned int node)
{
  const unsigned int physId = layer.links->nodeId(node);
  const unsigned int sourceState = m_network.addMultilayerNode({ layer.id, physId });

  double sumOutWeight = 0.0;
  for (const auto& target : m_layers) {
    if (m_limits.allow(layer.id, target.id))
      sumOutWeight += outWeightOf(*target.links, physId);
  }
  if (sumOutWeight <= 0)
    return;

  const double relaxRate = m_config.multilayerRelaxRate;
  for (const auto& target : m_layers) {
    if (!m_limits.allow(layer.id, target.id))
      continue;
    const bool isOwnLayer = target.id == layer.id;

    if (m_config.multilayerRelaxToSelf && !isOwnLayer) {
      // One link to the same physical node, with all the weight that would otherwise be
      // spread over the links the node has in that layer
      const double weight = relaxRate * outWeightOf(*target.links, physId) / sumOutWeight;
      if (weight >= minExpandedWeight)
        addLink(sourceState, m_network.addMultilayerNode({ target.id, physId }), weight);
      continue;
    }

    const OutLinks outLinks = outLinksOf(*target.links, physId);
    if (outLinks.empty())
      continue;
    double scale = relaxRate / sumOutWeight;
    if (isOwnLayer)
      scale += (1.0 - relaxRate) / layer.links->outWeight(node); // not zero, as there are out-links
    for (const auto e : outLinks.positions) {
      const unsigned int targetState = m_network.addMultilayerNode({ target.id, outLinks.targetId(e) });
      const double weight = scale * outLinks.weight(e);
      if (weight >= minExpandedWeight)
        addLink(sourceState, targetState, weight);
    }
  }
}

void MultilayerExpansion::printRelaxation() const
{
  Console::detail(1, "{} networks", m_layers.size());
  Console::detail(1, "relax rate: {:g}", m_config.multilayerRelaxRate);
  m_limits.print();
}

// --- Links between the layers simulated from how alike the node's links in them are ---

void MultilayerExpansion::expandByLayerSimilarity()
{
  startExpansion("generating state network from multilayer networks with simulated inter-layer links based on layer similarity");
  printRelaxation();
  Console::detail(1, "using Jensen-Shannon divergence");

  std::set<unsigned int> physIds;
  for (const auto& layer : m_layers)
    physIds.insert(layer.links->nodeIds().begin(), layer.links->nodeIds().end());
  for (const unsigned int physId : physIds)
    relaxToSimilarLayers(physId);
}

void MultilayerExpansion::relaxToSimilarLayers(unsigned int physId)
{
  const auto similarities = similarLayers(physId);
  const double relaxRate = m_config.multilayerRelaxRate;
  for (const auto& it : similarities) {
    const Layer& layer = *it.first;
    const auto& similar = it.second;
    const double outWeight = outWeightOf(*layer.links, physId);
    // The links within the layer keep their weights, and those to other layers are weighted against
    // them. At relax rate 1 there is nothing to weigh against: a node with other similar layers
    // never stays, and spreads its out-weight over those.
    const bool alwaysRelaxes = relaxRate >= 1.0 && similar.layers.size() > 1;
    double sumOfOthers = 0.0;
    for (const auto& targetIt : similar.layers)
      sumOfOthers += targetIt.first == &layer ? 0.0 : targetIt.second;

    for (const auto& targetIt : similar.layers) {
      const Layer& target = *targetIt.first;
      const bool isOwnLayer = &target == &layer;
      const double scale = isOwnLayer ? 1
          : alwaysRelaxes             ? targetIt.second * outWeight / sumOfOthers
                                      : targetIt.second * relaxRate / (1.0 - relaxRate) * outWeight / similar.sum;
      const OutLinks outLinks = outLinksOf(*target.links, physId);
      for (const auto e : outLinks.positions) {
        // The state node takes its weight, which is where teleportation lands, from the
        // link it is created for. A state node that is only linked to has none.
        const double weight = outLinks.weight(e);
        const unsigned int sourceState = m_network.addMultilayerNode({ layer.id, physId }, weight);
        const unsigned int targetState = m_network.addMultilayerNode({ target.id, outLinks.targetId(e) }, 0.0);
        if (isOwnLayer && alwaysRelaxes)
          continue;
        addLink(sourceState, targetState, weight == 0.0 ? 0.0 : scale * weight);
      }
    }
  }
}

std::map<const MultilayerExpansion::Layer*, MultilayerExpansion::Similarities> MultilayerExpansion::similarLayers(unsigned int physId) const
{
  // The similarity is symmetric, so each pair is compared once, with the first layer the
  // higher one, and kept in the directions the limits allow
  std::map<const Layer*, Similarities> similarities;
  for (const auto& layer1 : m_layers) {
    // A node without out-links in a layer has nothing to compare there
    const OutLinks links1 = outLinksOf(*layer1.links, physId);
    if (links1.empty())
      continue;
    const double outWeight1 = outWeightOf(*layer1.links, physId);

    for (auto it = firstLayerFrom(m_limits.lowestWithinReach(layer1.id)); it != m_layers.end() && it->id <= layer1.id; ++it) {
      const Layer& layer2 = *it;
      const bool down = m_limits.allow(layer1.id, layer2.id);
      const bool up = m_limits.allow(layer2.id, layer1.id);
      if (!down && !up)
        continue;
      const OutLinks links2 = outLinksOf(*layer2.links, physId);
      if (links2.empty())
        continue;

      bool haveCommonTarget = false;
      const double similarity = 1.0 - divergence(links1, outWeight1, links2, outWeightOf(*layer2.links, physId), haveCommonTarget);
      if (!haveCommonTarget || !(similarity >= m_config.multilayerJSRelaxLimit))
        continue;
      if (down)
        similarities[&layer1].add(layer2, similarity);
      if (up && &layer1 != &layer2)
        similarities[&layer2].add(layer1, similarity);
    }
  }
  return similarities;
}

double MultilayerExpansion::divergence(const OutLinks& links1, double outWeight1, const OutLinks& links2, double outWeight2, bool& haveCommonTarget)
{
  const double share1 = outWeight1 / (outWeight1 + outWeight2);
  const double share2 = outWeight2 / (outWeight1 + outWeight2);
  double entropy1 = 0.0;
  double entropy2 = 0.0;
  double entropyOfBoth = 0.0;

  // Step through the targets in either row, which are both sorted
  auto e1 = links1.positions.begin();
  auto e2 = links2.positions.begin();
  const auto end1 = links1.positions.end();
  const auto end2 = links2.positions.end();
  while (e1 != end1 || e2 != end2) {
    const bool in1 = e1 != end1 && (e2 == end2 || links1.targetId(*e1) <= links2.targetId(*e2));
    const bool in2 = e2 != end2 && (e1 == end1 || links2.targetId(*e2) <= links1.targetId(*e1));
    double p = 0.0;
    if (in1) {
      const double p1 = links1.weight(*e1) / outWeight1;
      entropy1 -= p1 * std::log2(p1);
      p += share1 * links1.weight(*e1) / outWeight1;
      ++e1;
    }
    if (in2) {
      const double p2 = links2.weight(*e2) / outWeight2;
      entropy2 -= p2 * std::log2(p2);
      p += share2 * links2.weight(*e2) / outWeight2;
      ++e2;
    }
    entropyOfBoth -= p * std::log2(p);
    haveCommonTarget = haveCommonTarget || (in1 && in2);
  }

  // Rounding can take it out of its range
  const double divergence = (share1 + share2) * entropyOfBoth - share1 * entropy1 - share2 * entropy2;
  if (divergence < 0.0)
    return 0.0;
  return divergence > 1.0 ? 1.0 : divergence;
}

// --- Links between the layers from the prior of the regularized flow ---

void MultilayerExpansion::expandRegularized()
{
  startExpansion("generating regularized state network from multilayer networks with simulated inter-layer links");
  Console::detail(1, "{} networks and {} physical nodes", m_layers.size(), m_network.physicalNodes().size());
  m_limits.print();
  if (m_limits.haveLimit())
    throw std::runtime_error("Relax limits not implemented for regularized flow");

  std::vector<std::vector<unsigned int>> nodesOfLayer;
  std::map<unsigned int, std::vector<unsigned int>> layersOfNode;
  for (const auto& layer : m_layers) {
    nodesOfLayer.push_back(nodesHeldBy(*layer.links));
    for (const unsigned int physId : nodesOfLayer.back())
      layersOfNode[physId].push_back(layer.id);
  }
  const double interLayerWeight = m_config.regularizationStrength * m_config.interRegularizationStrength * meanLinkWeight();
  for (std::size_t i = 0; i < m_layers.size(); ++i) {
    for (const unsigned int physId : nodesOfLayer[i])
      addRegularizedLinks(m_layers[i], physId, layersOfNode[physId], interLayerWeight);
  }
}

double MultilayerExpansion::meanLinkWeight() const
{
  double sumWeight = 0.0;
  std::size_t numLinks = 0;
  for (const auto& layer : m_layers) {
    const auto& rows = layer.links->rows();
    for (unsigned int node = 0; node < layer.links->numNodes(); ++node) {
      for (const auto e : rows.row(node)) {
        if (rows.weight(e) < minExpandedWeight || (m_config.noSelfLinks && rows.target(e) == node))
          continue;
        sumWeight += rows.weight(e);
        ++numLinks;
      }
    }
  }
  return numLinks > 0 ? sumWeight / static_cast<double>(numLinks) : 1.0;
}

std::vector<unsigned int> MultilayerExpansion::nodesHeldBy(const LayerLinks& links) const
{
  if (m_config.multilayerSkipAbsentNodes)
    return links.nodeIds();
  // A node is assumed to be in every layer, and unobserved where it has no links
  std::vector<unsigned int> physIds;
  physIds.reserve(m_network.physicalNodes().size());
  for (const auto& physNode : m_network.physicalNodes())
    physIds.push_back(physNode.first);
  return physIds;
}

void MultilayerExpansion::addRegularizedLinks(const Layer& layer, unsigned int physId, const std::vector<unsigned int>& layersOfNode, double interLayerWeight)
{
  const unsigned int sourceState = m_network.addMultilayerNode({ layer.id, physId });
  const OutLinks outLinks = outLinksOf(*layer.links, physId);
  for (const auto e : outLinks.positions) {
    const unsigned int targetState = m_network.addMultilayerNode({ layer.id, outLinks.targetId(e) });
    if (outLinks.weight(e) < minExpandedWeight)
      continue;
    m_network.addLink(sourceState, targetState, outLinks.weight(e));
    ++m_numLinks.intraLayer;
  }

  // The prior links the node across the layers that hold it, with a total strength of ln(number of
  // layers) links of the mean weight, so that it does not matter which unit the weights are in. A
  // node in one layer only has nothing to link to.
  const std::size_t numLayers = layersOfNode.size();
  if (numLayers < 2)
    return;
  const auto numTargets = m_config.noSelfLinks ? numLayers - 1 : numLayers;
  const double weight = interLayerWeight * std::log(static_cast<double>(numLayers)) / static_cast<double>(numTargets);
  for (const unsigned int targetLayer : layersOfNode) {
    if (m_config.noSelfLinks && targetLayer == layer.id)
      continue;
    addLink(sourceState, m_network.addMultilayerNode({ targetLayer, physId }), weight);
  }
}

} // namespace infomap
