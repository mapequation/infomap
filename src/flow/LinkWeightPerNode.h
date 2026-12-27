/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LINK_WEIGHT_PER_NODE_H_
#define LINK_WEIGHT_PER_NODE_H_

#include <algorithm>
#include <cstddef>
#include <limits>
#include <vector>

namespace infomap {
namespace detail {

  // The number of links of each node, and their total weight. The Bayesian prior of the
  // regularized flow models takes the weight of its links from the mean of these.
  struct LinkWeightPerNode {
    explicit LinkWeightPerNode(unsigned int numNodes) : numLinks(numNodes, 0), weight(numNodes, 0.0) {}

    void add(unsigned int node, double linkWeight)
    {
      ++numLinks[node];
      weight[node] += linkWeight;
    }

    // The mean weight of the links of each node. A node without links gets the smallest mean in
    // its layer, and 1 if no node there has links. layerOf gives the layer index of a node.
    template <typename LayerOf>
    std::vector<double> means(unsigned int numLayers, LayerOf layerOf) const
    {
      constexpr double none = std::numeric_limits<double>::max();
      std::vector<double> smallest(numLayers, none);
      std::vector<double> mean(weight.size());
      const auto numNodes = static_cast<unsigned int>(weight.size());
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (numLinks[i] == 0)
          continue;
        mean[i] = weight[i] / numLinks[i];
        smallest[layerOf(i)] = std::min(smallest[layerOf(i)], mean[i]);
      }
      std::replace(smallest.begin(), smallest.end(), none, 1.0);
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (numLinks[i] == 0)
          mean[i] = smallest[layerOf(i)];
      }
      return mean;
    }

    // The same with all nodes in one layer
    std::vector<double> means() const
    {
      return means(1, [](unsigned int) { return 0U; });
    }

    std::vector<unsigned int> numLinks;
    std::vector<double> weight;
  };

} // namespace detail
} // namespace infomap

#endif // LINK_WEIGHT_PER_NODE_H_
