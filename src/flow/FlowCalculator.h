/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_CALCULATOR_H_
#define FLOW_CALCULATOR_H_

namespace infomap {

struct Config;
class StateNetwork;

namespace flow {

  // Calculates the flow of the links and nodes of the network, by the flow model of the config
  void calculateFlow(StateNetwork& network, const Config& config);

} // namespace flow
} // namespace infomap

#endif // FLOW_CALCULATOR_H_
