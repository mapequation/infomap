/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MARKOV_TIME_H_
#define MARKOV_TIME_H_

#include "NetworkFlow.h"

#include <vector>

namespace infomap {

class StateNetwork;
struct Config;

namespace flow {

  // The Markov time of each node, by its index in the network, from the flow on the nodes. Empty
  // when it is 1 for all.
  std::vector<double> calcNodeMarkovTimes(const StateNetwork&, const std::vector<NetworkFlow::Node>& nodes, const Config&);

} // namespace flow
} // namespace infomap

#endif // MARKOV_TIME_H_
