/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef EDGE_SCRATCH_H_
#define EDGE_SCRATCH_H_

#include "InfoEdge.h"

#include <cstdint>
#include <vector>

namespace infomap {

// Where the edges of a leaf node that stores none are written. They are valid until its next use.
// It has room for the node with most edges so far.
struct EdgeScratch {
  std::vector<InfoEdge> edges;
  // For the links to a node in factored form, in the order that form gives them
  std::vector<unsigned int> sources;
  std::vector<double> flows;
};

// Which edges of a leaf node: all of them, or those to and from its own layer
enum class EdgeScope : std::uint8_t { All,
                                      WithinLayer };

} // namespace infomap

#endif // EDGE_SCRATCH_H_
