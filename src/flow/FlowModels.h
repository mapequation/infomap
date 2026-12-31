/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_MODELS_H_
#define FLOW_MODELS_H_

namespace infomap {

struct Config;
class StateNetwork;

namespace flow {

  struct FlowWorkspace;

  // The flow models. Each makes the weights of the links into flow, and sets the flow of the nodes.
  // Those that can throw are not noexcept: a throw escaping a noexcept function calls std::terminate
  // rather than reaching Infomap's error handler.

  void calcUndirectedFlow(FlowWorkspace&) noexcept;
  void calcDirdirFlow(FlowWorkspace&, const Config&) noexcept;
  void calcRawdirFlow(FlowWorkspace&) noexcept;
  void usePrecomputedFlow(FlowWorkspace&, const StateNetwork&);

  void calcDirectedFlow(FlowWorkspace&, const StateNetwork&, const Config&) noexcept;
  // For links in factored form (ImplicitLinks), which get their flow in the network
  void calcDirectedImplicitFlow(FlowWorkspace&, StateNetwork&, const Config&);

  void calcDirectedRegularizedFlow(FlowWorkspace&, const StateNetwork&, const Config&) noexcept;
  void calcUndirectedRegularizedFlow(FlowWorkspace&, const StateNetwork&, const Config&) noexcept;
  // For a memory network with a state for what the input does not have, see addUnobservedStates()
  void calcDirectedRegularizedMemoryFlow(FlowWorkspace&, const StateNetwork&, const Config&);
  // Throws if this build is without the feature
  void calcDirectedRegularizedMultilayerFlow(FlowWorkspace&, const StateNetwork&, const Config&);

  // The walk of --multilayer-relax-to-self
  void calcDirectedRelaxToSelfFlow(FlowWorkspace&, const StateNetwork&, const Config&) noexcept;
  // Then puts the flow that crosses to another layer on the links that it goes on along there
  void relayInterLayerFlow(FlowWorkspace&, const StateNetwork&);

  // The walk of --bipartite-teleportation
  void calcDirectedBipartiteFlow(FlowWorkspace&, const StateNetwork&, const Config&);
  // After any model on a bipartite network: moves the flow of the feature nodes to the ordinary
  // nodes. False if they keep it.
  bool adjustBipartiteFlow(FlowWorkspace&, const Config&);

} // namespace flow
} // namespace infomap

#endif // FLOW_MODELS_H_
