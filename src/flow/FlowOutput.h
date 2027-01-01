/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_OUTPUT_H_
#define FLOW_OUTPUT_H_

namespace infomap {

struct Config;
struct NetworkFlow;
class StateNetwork;

namespace flow {

  struct FlowWorkspace;

  // Gives the flow in the order of the nodes and links of the network, with what enters and exits
  // each node, and tells the user how it was worked out
  NetworkFlow makeNetworkFlow(const FlowWorkspace&, const StateNetwork&, const Config&);

} // namespace flow
} // namespace infomap

#endif // FLOW_OUTPUT_H_
