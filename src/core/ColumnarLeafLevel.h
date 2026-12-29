/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARLEAFLEVEL_H_
#define COLUMNARLEAFLEVEL_H_

#include "ColumnarLevel.h"

#include <vector>

namespace infomap {

struct Config;
class InfoNode;
class StateNetwork;

// The leaf level of the columnar search, with the links that the map equation codes and without
// self-links. From a network with flow, in the order of its nodes. The incoming links are the
// outgoing ones by their other end, and take as much memory, so they can be left out.
ColumnarLevel makeColumnarLeafLevel(const StateNetwork& network, const Config& config, bool withIncomingLinks = true);
// From the leaf nodes of a tree, where links to other nodes than these are left out
ColumnarLevel makeColumnarLeafLevel(const std::vector<InfoNode*>& leafNodes);

} // namespace infomap

#endif // COLUMNARLEAFLEVEL_H_
