/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_COLUMNS_H_
#define NETWORK_COLUMNS_H_

#include "Network.h"

#include <cstddef>
#include <string>
#include <vector>

namespace infomap {

/**
 * Adds many nodes or links to a network in one call. Python and R have them as columns, and one
 * call for each row would be slow from there. Every column must have a value for each row.
 */
namespace columns {

  // Throws unless a column of `size` values has one for each of `numIds` ids
  void requireValuePerId(std::size_t numIds, std::size_t size);

  // Call add(ids[i], values[i]...) for each row in order
  template <typename Add, typename... Values>
  void forEachRow(Add add, const std::vector<unsigned int>& ids, const Values&... values)
  {
    for (const std::size_t size : { ids.size(), values.size()... })
      requireValuePerId(ids.size(), size);
    for (std::size_t i = 0; i < ids.size(); ++i)
      add(ids[i], values[i]...);
  }

} // namespace columns

// With names, weights or both, as Network::addNode takes them
template <typename... Values>
void addNodes(Network& network, const std::vector<unsigned int>& ids, const Values&... values)
{
  columns::forEachRow([&](const auto&... row) { network.addNode(row...); }, ids, values...);
}

// With names, weights or both, as Network::addStateNode takes them
template <typename... Values>
void addStateNodes(Network& network, const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const Values&... values)
{
  columns::forEachRow([&](const auto&... row) { network.addStateNode(row...); }, ids, physIds, values...);
}

void addNames(Network& network, const std::vector<unsigned int>& ids, const std::vector<std::string>& names);

void addLinks(Network& network, const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights);

// With the state id that each node gets, as Network::addMultilayerNode takes it
void addMultilayerNodes(Network& network, const std::vector<unsigned int>& stateIds, const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& nodeIds, const std::vector<double>& weights);

void addMultilayerLinks(Network& network, const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights);

void addMultilayerIntraLinks(Network& network, const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights);

void addMultilayerInterLinks(Network& network, const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& nodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<double>& weights);

} // namespace infomap

#endif // NETWORK_COLUMNS_H_
