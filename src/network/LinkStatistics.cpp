/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LinkStatistics.h"
#include "StateNetwork.h"
#include "../utils/infomath.h"

namespace infomap {

LinkStatistics calcLinkStatistics(const StateNetwork& network, bool isUndirected)
{
  const auto numNodes = network.numNodes();
  LinkStatistics links { std::vector<unsigned int>(numNodes, 0), std::vector<unsigned int>(numNodes, 0), std::vector<double>(numNodes, 0.0), std::vector<bool>(numNodes, false) };
  std::vector<double> sumWeight(numNodes, 0.0);
  network.forEachLink([&](unsigned int source, unsigned int target, double weight, double) {
    if (source == target)
      return;
    ++links.outDegree[source];
    ++links.inDegree[target];
    const double weightEntropy = infomath::plogp(weight);
    links.entropy[source] -= weightEntropy;
    sumWeight[source] += weight;
    if (isUndirected) {
      links.entropy[target] -= weightEntropy;
      sumWeight[target] += weight;
    }
  });
  for (unsigned int i = 0; i < numNodes; ++i) {
    links.entropy[i] = sumWeight[i] > 1e-9 ? (links.entropy[i] + infomath::plogp(sumWeight[i])) / sumWeight[i] : 0;
    links.isDangling[i] = network.isDangling(i);
  }
  return links;
}

} // namespace infomap
