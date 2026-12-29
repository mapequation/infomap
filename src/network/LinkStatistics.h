/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LINK_STATISTICS_H_
#define LINK_STATISTICS_H_

#include <vector>

namespace infomap {

class StateNetwork;

// Of the links of each node, by node index, except the one to itself
struct LinkStatistics {
  std::vector<unsigned int> outDegree;
  std::vector<unsigned int> inDegree;
  std::vector<double> entropy; // Of the weights, of the links in both directions if undirected
  std::vector<bool> isDangling; // Without any link out, also to itself
};

LinkStatistics calcLinkStatistics(const StateNetwork& network, bool isUndirected);

} // namespace infomap

#endif // LINK_STATISTICS_H_
