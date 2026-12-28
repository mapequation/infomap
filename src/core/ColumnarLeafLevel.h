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

namespace infomap {

struct Config;
class StateNetwork;

// The leaf level of the columnar search, from a network with flow: the nodes in node order, with
// the links the map equation codes, self-links left out.
ColumnarLevel makeColumnarLeafLevel(const StateNetwork& network, const Config& config);

} // namespace infomap

#endif // COLUMNARLEAFLEVEL_H_
