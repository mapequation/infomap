/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MULTILAYER_EXPANSION_H_
#define MULTILAYER_EXPANSION_H_

#include "LayerLinks.h"
#include "RelaxLimits.h"
#include "../utils/Range.h"

#include <map>
#include <utility>
#include <vector>

namespace infomap {

struct Config;
class Network;

// A physical node in a layer
struct LayerNode {
  unsigned int layer, node;
  explicit LayerNode(unsigned int layer = 0, unsigned int node = 0) : layer(layer), node(node) {}

  bool operator<(const LayerNode other) const
  {
    return layer == other.layer ? node < other.node : layer < other.layer;
  }
};

// A multilayer network as entered: the links within each layer, the links from a node in one
// layer to the same node in another, and those from a node in one layer to any node in another
struct MultilayerInput {
  std::map<unsigned int, LayerLinks> layers;
  std::map<LayerNode, std::map<unsigned int, double>> interLinks;
  std::map<LayerNode, std::map<LayerNode, double>> crossLinks;
  // Set if the links were given between state nodes: the state nodes, also those without links.
  // Then the links between the layers are given too, even if there are none.
  std::vector<LayerNode> stateNodes;

  bool empty() const { return layers.empty() && interLinks.empty() && crossLinks.empty(); }
  bool isGivenByStateNodes() const { return !stateNodes.empty(); }
  bool givesLinksBetweenLayers() const { return !interLinks.empty() || !crossLinks.empty() || isGivenByStateNodes(); }

  void add(MultilayerInput other)
  {
    for (auto& layer : other.layers)
      layers[layer.first].add(std::move(layer.second));
    for (const auto& it : other.interLinks) {
      for (const auto& link : it.second)
        interLinks[it.first][link.first] += link.second;
    }
    for (const auto& it : other.crossLinks) {
      for (const auto& link : it.second)
        crossLinks[it.first][link.first] += link.second;
    }
    stateNodes.insert(stateNodes.end(), other.stateNodes.begin(), other.stateNodes.end());
  }

  void clear()
  {
    layers.clear();
    interLinks.clear();
    crossLinks.clear();
    stateNodes.clear();
  }
};

// Whether a multilayer network is expanded to the same links with either settings
bool expandAlike(const Config& a, const Config& b);

// The expansion drops a link with a weight below this
constexpr double minExpandedWeight = 1e-16;

/**
 * Turns a multilayer network into a state network, with one state node for each physical
 * node in each layer.
 *
 * Links between the layers are either given or simulated by relaxation: a walker in a state
 * node follows the links of its own layer, or with the relax rate those of its physical
 * node in any layer.
 *
 * State nodes get their ids in the order they are created, so the order of the loops is
 * part of the result.
 */
class MultilayerExpansion {
public:
  struct NumLinks {
    unsigned int intraLayer = 0;
    unsigned int interLayer = 0;
  };

  MultilayerExpansion(Network& network, MultilayerInput& input, const Config& config);

  // Adds the state nodes and their links to the network, and clears the input
  NumLinks expand();

private:
  struct Layer {
    unsigned int id;
    const LayerLinks* links;
  };

  // The links from a node
  struct OutLinks {
    const LayerLinks* layer = nullptr;
    IndexRange positions = { IndexIterator(), IndexIterator() }; // In the rows of the layer

    bool empty() const { return positions.empty(); }
    unsigned int targetId(unsigned int link) const { return layer->nodeId(layer->rows().target(link)); }
    double weight(unsigned int link) const { return layer->rows().weight(link); }
  };

  void prepareLayers();

  // Given links between the layers
  void expandGivenInterLinks();
  void addGivenInterLinks();
  void addIntraLayerLinks();
  // Spread over the links the node has in the target layer, in proportion to their weights
  void addInterLayerLink(unsigned int sourceLayer, unsigned int physId, unsigned int targetLayer, double weight);

  // How much alike the links of a node in one layer are to those it has in others
  struct Similarities {
    double sum = 0.0;
    std::map<const Layer*, double> layers;

    void add(const Layer& layer, double similarity)
    {
      sum += similarity;
      layers[&layer] = similarity;
    }
  };

  // Simulated links between the layers
  void expandByNodeStrength();
  void relaxStateNode(const Layer& layer, unsigned int node);
  void expandByLayerSimilarity();
  void relaxToSimilarLayers(unsigned int physId);
  // By ascending layer, as the layers are kept in one array
  std::map<const Layer*, Similarities> similarLayers(unsigned int physId) const;
  void expandRegularized();
  // The mean weight of the links between nodes, or 1 if there are none
  double meanLinkWeight() const;
  void addRegularizedLinks(const Layer& layer, unsigned int physId, const std::vector<unsigned int>& layersOfNode);
  // The physical nodes that the prior takes each layer to have
  std::vector<std::vector<unsigned int>> nodesOfLayers() const;

  void addLink(unsigned int sourceState, unsigned int targetState, double weight);
  void printRelaxation() const;

  std::vector<Layer>::const_iterator firstLayerFrom(unsigned int layerId) const;
  const Layer* findLayer(unsigned int layerId) const;
  static OutLinks outLinksOf(const LayerLinks& links, unsigned int physId);
  static double outWeightOf(const LayerLinks& links, unsigned int physId);

  // The Jensen-Shannon divergence between the links of a node in two layers, given their
  // summed weights. Sets haveCommonTarget if any of them go to the same node.
  static double divergence(const OutLinks& links1, double outWeight1, const OutLinks& links2, double outWeight2, bool& haveCommonTarget);

  Network& m_network;
  MultilayerInput& m_input;
  const Config& m_config;
  RelaxLimits m_limits;
  std::vector<Layer> m_layers; // by ascending id
  NumLinks m_numLinks;
};

} // namespace infomap

#endif // MULTILAYER_EXPANSION_H_
