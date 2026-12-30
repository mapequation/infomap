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

// A multilayer network as entered: the links within each layer, and the links from a node
// in one layer to the same node in another
struct MultilayerInput {
  std::map<unsigned int, LayerLinks> layers;
  std::map<LayerNode, std::map<unsigned int, double>> interLinks;

  bool empty() const { return layers.empty() && interLinks.empty(); }

  void add(MultilayerInput other)
  {
    for (auto& layer : other.layers)
      layers[layer.first].add(std::move(layer.second));
    for (const auto& it : other.interLinks) {
      for (const auto& link : it.second)
        interLinks[it.first][link.first] += link.second;
    }
  }

  void clear()
  {
    layers.clear();
    interLinks.clear();
  }
};

// Whether a multilayer network is expanded to the same links with either settings
bool expandAlike(const Config& a, const Config& b);

// The expansion drops a link with a weight below this
constexpr double minExpandedWeight = 1e-16;

/**
 * What the links from a state node weigh when it relaxes: its links in its own layer
 * relax + intra times their weight, and those of its physical node in other layers relax times it.
 *
 * Divided by their sum, the weights are the step probabilities. That sum is the out-weight that the
 * node has in its own layer, since teleportation lands on a node by its weight there (De Domenico
 * et al. 2015, eq. 4). Undirected links then give the nodes a flow in proportion to their weight,
 * whatever the teleportation probability.
 *
 * A node without links out in its own layer always relaxes. No teleportation is to land on it, but
 * the walk needs its links to go on, so they weigh next to nothing.
 */
struct RelaxedWeights {
  double relax;
  double intra;
  double minWeight; // The expansion drops a link with a step probability below minExpandedWeight

  RelaxedWeights(double relaxRate, double outWeightInLayer, double outWeightInAllLayers)
  {
    const double sum = outWeightInLayer > 0.0 ? outWeightInLayer : 1e-12 * outWeightInAllLayers;
    relax = relaxRate * sum / outWeightInAllLayers;
    intra = outWeightInLayer > 0.0 ? 1.0 - relaxRate : 0.0;
    minWeight = minExpandedWeight * sum;
  }
};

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
  // The mean weight of the links within the layers, or 1 if there are none
  double meanLinkWeight() const;
  // interLayerWeight is the weight of the prior links from a state node to those in other layers,
  // relative to ln(number of layers of the node)
  void addRegularizedLinks(const Layer& layer, unsigned int physId, const std::vector<unsigned int>& layersOfNode, double interLayerWeight);
  // The physical nodes that the prior takes a layer to have
  std::vector<unsigned int> nodesHeldBy(const LayerLinks& links) const;

  void addLink(unsigned int sourceState, unsigned int targetState, double weight);
  void printRelaxation() const;

  std::vector<Layer>::const_iterator firstLayerFrom(unsigned int layerId) const;
  const Layer* findLayer(unsigned int layerId) const;
  static OutLinks outLinksOf(const LayerLinks& links, unsigned int physId);
  static double outWeightOf(const LayerLinks& links, unsigned int physId);

  // The Jensen-Shannon divergence between the links of a node in two layers, given their
  // summed weights. The two layers count alike (Aslak et al. 2018, eq. 2). Sets haveCommonTarget
  // if any of the links go to the same node.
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
