/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FACTORED_EXPANSION_H_
#define FACTORED_EXPANSION_H_

#include "ImplicitLinks.h"
#include "LayerLinks.h"

#include <limits>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

struct Config;
class Network;

/**
 * Expands a multilayer network as MultilayerExpansion does by node strength, but keeps the
 * links in factored form (see ImplicitLinks) instead of adding each one. The state nodes
 * get the same ids, and the links the same weights.
 *
 * The factored form holds when every state node relaxes to all layers of its physical node,
 * and no link is dropped.
 */
class FactoredExpansion {
public:
  FactoredExpansion(Network& network, std::map<unsigned int, LayerLinks>& layers, const Config& config);

  // Returns false if there is no factored form. The network may then have been given state
  // nodes, but only ones that the expansion link by link creates too, with the same ids.
  // Otherwise the links of each layer are released when they have been entered.
  bool expand();

  unsigned long long numLinks() const { return m_numLinks; }

private:
  struct Layer {
    unsigned int id;
    LayerLinks* links;
    // Per node of the layer
    std::vector<unsigned int> physIndices;
    std::vector<unsigned int> stateIds;
  };

  // What the state nodes of a physical node have in common
  struct PhysicalNode {
    double sumOutWeight = 0.0;
    double minWeight = std::numeric_limits<double>::infinity();
    unsigned long long outDegree = 0;
    bool haveTargets = false;
    // The layer and the node in it, for each layer with links from the node
    std::vector<std::pair<unsigned int, unsigned int>> rows;
  };

  bool isSupported() const;
  void gatherPhysicalNodes();
  bool dropsSelfLinks() const;
  bool dropsLightLinks() const;
  void addStateNodes();
  unsigned int stateIdOf(Layer& layer, unsigned int node);
  void addTargetsOf(PhysicalNode& physNode);
  void addScales(const Layer& layer, unsigned int node, const PhysicalNode& physNode);
  void addNodeGroups();
  bool haveSharedStateNodes() const;
  void moveLinks();

  Network& m_network;
  const Config& m_config;
  std::vector<Layer> m_layers;
  std::vector<PhysicalNode> m_physNodes;
  std::unique_ptr<ImplicitLinks::Build> m_build;
  unsigned long long m_numLinks = 0;
  unsigned int m_numSelfLinks = 0;
};

} // namespace infomap

#endif // FACTORED_EXPANSION_H_
