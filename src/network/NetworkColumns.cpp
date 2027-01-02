/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "NetworkColumns.h"
#include "../utils/format.h"

#include <stdexcept>

namespace infomap {

namespace {

  template <typename Column, typename... Columns>
  void requireSameLength(const char* names, const Column& first, const Columns&... others)
  {
    for (const std::size_t size : { others.size()... }) {
      if (size != first.size())
        throw std::invalid_argument(fmt::format(FMT_STRING("{} must have the same length"), names));
    }
  }

} // namespace

void columns::requireValuePerId(std::size_t numIds, std::size_t size)
{
  if (size != numIds)
    throw std::invalid_argument(fmt::format(FMT_STRING("Every column must hold one value per id: {} ids, {} values"), numIds, size));
}

void addNames(Network& network, const std::vector<unsigned int>& ids, const std::vector<std::string>& names)
{
  columns::forEachRow([&](unsigned int id, const std::string& name) { network.addName(id, name); }, ids, names);
}

void addLinks(Network& network, const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights)
{
  columns::forEachRow([&](unsigned int sourceId, unsigned int targetId, double weight) { network.addLink(sourceId, targetId, weight); }, sourceIds, targetIds, weights);
}

void addMultilayerNodes(Network& network, const std::vector<unsigned int>& stateIds, const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& nodeIds, const std::vector<double>& weights)
{
  requireSameLength("stateIds, layerIds, nodeIds, and weights", stateIds, layerIds, nodeIds, weights);
  for (std::size_t i = 0; i < stateIds.size(); ++i) {
    network.addMultilayerNode(stateIds[i], { layerIds[i], nodeIds[i] }, weights[i]);
  }
}

void addMultilayerLinks(Network& network, const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights)
{
  requireSameLength("sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, and weights", sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights);
  for (std::size_t i = 0; i < sourceLayerIds.size(); ++i) {
    network.addMultilayerLink({ sourceLayerIds[i], sourceNodeIds[i] }, { targetLayerIds[i], targetNodeIds[i] }, weights[i]);
  }
}

void addMultilayerIntraLinks(Network& network, const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights)
{
  requireSameLength("layerIds, sourceNodeIds, targetNodeIds, and weights", layerIds, sourceNodeIds, targetNodeIds, weights);
  for (std::size_t i = 0; i < layerIds.size(); ++i) {
    network.addMultilayerIntraLink(layerIds[i], sourceNodeIds[i], targetNodeIds[i], weights[i]);
  }
}

void addMultilayerInterLinks(Network& network, const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& nodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<double>& weights)
{
  requireSameLength("sourceLayerIds, nodeIds, targetLayerIds, and weights", sourceLayerIds, nodeIds, targetLayerIds, weights);
  for (std::size_t i = 0; i < sourceLayerIds.size(); ++i) {
    network.addMultilayerInterLink({ sourceLayerIds[i], nodeIds[i] }, targetLayerIds[i], weights[i]);
  }
}

} // namespace infomap
