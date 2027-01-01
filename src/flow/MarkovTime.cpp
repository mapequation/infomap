/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MarkovTime.h"
#include "../config/Config.h"
#include "../network/LinkStatistics.h"
#include "../network/StateNetwork.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cmath>

namespace infomap {
namespace flow {

  namespace {

    // How many ways the walk has to go from each node, and from the node that has the most
    struct LocalScales {
      std::vector<double> ofNode;
      double largest = 0.0;
    };

    // From the entropy of the link weights of each node
    LocalScales scalesFromEntropy(const StateNetwork& network, const Config& config)
    {
      const auto toScale = [&](double entropy) { return infomath::linlog(std::pow(2.0, entropy), -config.variableMarkovTimeDamping); };
      const auto entropy = calcLinkStatistics(network, config.isUndirectedFlow()).entropy;
      LocalScales scales;
      scales.ofNode.resize(entropy.size());
      std::transform(entropy.begin(), entropy.end(), scales.ofNode.begin(), toScale);
      scales.largest = toScale(std::max(0.0, *std::max_element(entropy.begin(), entropy.end())));
      return scales;
    }

    // From the effective degree of each node, which is its share of the flow times the degree of
    // the network
    LocalScales scalesFromDegree(const StateNetwork& network, const std::vector<NetworkFlow::Node>& nodes, const Config& config)
    {
      const double sumDegree = network.sumDegree();
      const auto toScale = [&](double effectiveDegree) { return infomath::linlog(effectiveDegree, config.variableMarkovTimeDamping); };
      double maxFlow = 0.0;
      LocalScales scales;
      scales.ofNode.reserve(nodes.size());
      for (const auto& node : nodes) {
        maxFlow = std::max(maxFlow, node.flow);
        scales.ofNode.push_back(toScale(std::max(config.variableMarkovTimeMinLocalScale, node.flow * sumDegree)));
      }
      // With the walk's own flow the largest effective degree is at least 1, but node weights as
      // flow or the teleportation flow under --regularized can put it below, and its log would
      // scale the links by a negative Markov time.
      scales.largest = toScale(std::max(1.0, maxFlow * sumDegree));
      return scales;
    }

  } // namespace

  std::vector<double> calcNodeMarkovTimes(const StateNetwork& network, const std::vector<NetworkFlow::Node>& nodes, const Config& config)
  {
    // Without links, there is nothing to rescale
    const bool isVariable = config.variableMarkovTime && network.sumDegree() > 0;
    if (config.markovTime == 1.0 && !isVariable)
      return {};
    if (!isVariable)
      return std::vector<double>(network.numNodes(), config.markovTime);

    // Long where the walk has few ways to go, and short where it has many: the largest local scale
    // over the one of the node
    const auto scales = config.variableMarkovTimeDamping < 0 ? scalesFromEntropy(network, config) : scalesFromDegree(network, nodes, config);
    // The local scales are at least minScale, so the largest one is too. Otherwise a largest
    // effective degree below 2 would scale every link by less than 1, and by 0 at degree 1.
    const double minScale = config.variableMarkovTimeMinLocalScale;
    const double maxScale = std::max(minScale, scales.largest);
    std::vector<double> markovTimes(network.numNodes());
    std::transform(scales.ofNode.begin(), scales.ofNode.end(), markovTimes.begin(), [&](double scale) { return config.markovTime * (maxScale / std::max(minScale, scale)); });
    return markovTimes;
  }

} // namespace flow
} // namespace infomap
