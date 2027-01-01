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
struct NetworkFlow;
class StateNetwork;

namespace flow {

  // Puts the links in the form that the flow model of the config reads them in. It does not change
  // what links there are.
  void arrangeLinks(StateNetwork& network, const Config& config);

  // The flow on the nodes and links of the network, by the flow model of the config. The links have
  // to be arranged for it.
  NetworkFlow calculateFlow(const StateNetwork& network, const Config& config);

} // namespace flow
} // namespace infomap

#endif // FLOW_CALCULATOR_H_
