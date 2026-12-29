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
class StateNetwork;

namespace flow {

  struct FlowWorkspace;

  // Writes the flow to the links and nodes of the network, with what enters and exits each node, and
  // tells the user how it was worked out
  void writeFlow(FlowWorkspace&, StateNetwork&, const Config&) noexcept;

} // namespace flow
} // namespace infomap

#endif // FLOW_OUTPUT_H_
