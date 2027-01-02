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
class Network;

namespace flow {

  struct FlowWorkspace;

  // The flow models. Each makes the weights of the links into flow, and sets the flow of the nodes.
  // None is noexcept, as all take memory for each node or link.

  void calcUndirectedFlow(FlowWorkspace&);
  void calcDirdirFlow(FlowWorkspace&, const Config&);
  void calcRawdirFlow(FlowWorkspace&);
  void usePrecomputedFlow(FlowWorkspace&, const Network&);

  void calcDirectedFlow(FlowWorkspace&, const Network&, const Config&);
  // For links in factored form (ImplicitLinks), which are not listed
  void calcDirectedImplicitFlow(FlowWorkspace&, const Network&, const Config&);

  void calcDirectedRegularizedFlow(FlowWorkspace&, const Network&, const Config&);
  void calcUndirectedRegularizedFlow(FlowWorkspace&, const Network&, const Config&);
  void calcDirectedRegularizedMemoryFlow(FlowWorkspace&, const Network&, const Config&);
  // Throws if this build is without the feature
  void calcDirectedRegularizedMultilayerFlow(FlowWorkspace&, const Network&, const Config&);

  // The walk of --multilayer-relax-to-self
  void calcDirectedRelaxToSelfFlow(FlowWorkspace&, const Network&, const Config&);
  // Then puts the flow that crosses to another layer on the links that it goes on along there
  void relayInterLayerFlow(FlowWorkspace&, const Network&);

  // The walk of --bipartite-teleportation
  void calcDirectedBipartiteFlow(FlowWorkspace&, const Network&, const Config&);
  // After any model on a bipartite network: moves the flow of the feature nodes to the ordinary
  // nodes. False if they keep it.
  bool adjustBipartiteFlow(FlowWorkspace&, const Config&);

} // namespace flow
} // namespace infomap

#endif // FLOW_MODELS_H_
