/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_FLOW_H_
#define NETWORK_FLOW_H_

#include "../network/ImplicitLinks.h"
#include "../network/StateNetwork.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <vector>

namespace infomap {

// The outcome of the power iteration for the flow, if there was one
struct FlowConvergence {
  bool haveIteration = false;
  // The error is within tolerance or at the rounding floor, which can be so also when the
  // last allowed iteration is the one that gets there
  bool converged = true;
  unsigned int iterations = 0;
  double error = 0.0;
  // The plain iteration's change shrank by this factor per step: an estimate of the
  // walk's second-largest eigenvalue, so how slowly it mixes. NaN if never measured.
  double rate = std::numeric_limits<double>::quiet_NaN();
  // How many steps had their result mixed with earlier ones. Fewer than all of the slow ones
  // when that did not pay for its cost and the iteration went on without it.
  unsigned int acceleratedIterations = 0;
};

/**
 * The flow on the nodes and links of a network: how often a walk on it visits each node and
 * takes each link.
 *
 * flow::calculateFlow() makes it from a network, which it leaves as it is. It holds its values by
 * the index of the nodes and the order of the links, so to read it takes the network as well.
 * One that is made without a network has no flow on any node or link.
 */
struct NetworkFlow {
  struct Node {
    double flow = 0.0;
    // As a module of its own: with the teleportation, but not the flow from the node to itself
    double enterFlow = 0.0;
    double exitFlow = 0.0;
    double teleportFlow = 0.0; // out of the node
    double teleportWeight = 0.0; // share of the teleportation that lands on the node
  };

  // By node index. Empty if there is no flow.
  std::vector<Node> nodes;
  // In the order of StateNetwork::forEachLink(). Empty if the links are in factored form.
  std::vector<double> links;
  // For links in factored form. The search reads it also when the rest of the flow is gone.
  std::shared_ptr<const ImplicitLinks::FlowScales> factoredLinks;
  double sumLinkFlow = 0.0;
  // Whether the teleportation out of each node stays in its layer (regularized multilayer flow)
  bool teleportsWithinLayers = false;
  // Whether it goes to the other side of a bipartite network (regularized flow)
  bool teleportsToOtherSide = false;

  // The Markov time of each node, by index, or none when it is 1 for all. A link has that of its
  // source. Under undirected flow it has the smaller one of its two ends, so that it does not
  // depend on the direction it is listed in.
  std::vector<double> markovTimes;
  bool linksTakeSmallerMarkovTime = false;

  FlowConvergence convergence;

  // See StateNetwork::revision()
  const StateNetwork* network = nullptr;
  unsigned long networkRevision = 0;

  // False if the network has been edited since, so that the values are not of its nodes and links
  bool isOf(const StateNetwork& other) const { return network == &other && networkRevision == other.revision(); }

  Node node(std::size_t index) const { return nodes.empty() ? Node() : nodes[index]; }

  // Whether the walker can land on any node when it teleports, whichever node it is on
  bool canTeleportAnywhere() const { return !teleportsWithinLayers && !teleportsToOtherSide; }

  // Calls fn(layer, flow, weight) for each layer that the node with the index takes part in the
  // teleportation of, with the flow that teleports from the node to somewhere in the layer, and the
  // share of all that lands in the layer that lands on the node. The sides of a bipartite network
  // are two layers, where a node teleports to the one that it is not in. Nothing if the walker can
  // land anywhere.
  template <typename Fn>
  void forEachTeleportLayer(const StateNetwork& of, const StateNetwork::StateNode& stateNode, std::size_t index, Fn&& fn) const
  {
    const Node values = node(index);
    if (teleportsWithinLayers) {
      fn(stateNode.layerId, values.teleportFlow, values.teleportWeight);
    } else if (teleportsToOtherSide) {
      const unsigned int side = of.isFeature(stateNode) ? 1 : 0;
      fn(1 - side, values.teleportFlow, 0.0);
      fn(side, 0.0, values.teleportWeight);
    }
  }

  // fn(srcIndex, targetIndex, weight, flow), in the order of StateNetwork::forEachLink()
  template <typename Fn>
  void forEachLink(const StateNetwork& of, Fn&& fn) const
  {
    if (factoredLinks) {
      const ImplicitLinks& factored = of.implicitLinks();
      for (unsigned int s = 0; s < factored.numNodes(); ++s)
        factored.forEachLinkFrom(s, *factoredLinks, [&](unsigned int t, double weight, double flow) { fn(s, t, weight, flow); });
      return;
    }
    if (links.empty()) {
      of.forEachLink([&](unsigned int s, unsigned int t, double weight) { fn(s, t, weight, 0.0); });
      return;
    }
    auto flow = links.cbegin();
    of.forEachLink([&](unsigned int s, unsigned int t, double weight) { fn(s, t, weight, *flow++); });
  }

  // fn(srcIndex, targetIndex, flow) in the same order, also when the weights are released
  template <typename Fn>
  void forEachLinkFlow(const StateNetwork& of, Fn&& fn) const
  {
    if (factoredLinks) {
      forEachLink(of, [&](unsigned int s, unsigned int t, double, double flow) { fn(s, t, flow); });
      return;
    }
    if (links.empty()) {
      of.forEachLinkEnds([&](unsigned int s, unsigned int t) { fn(s, t, 0.0); });
      return;
    }
    auto flow = links.cbegin();
    of.forEachLinkEnds([&](unsigned int s, unsigned int t) { fn(s, t, *flow++); });
  }

  // --- The link flow that the map equation codes, which Markov time scales. The values above stay
  // those of Markov time 1, as getLinks(flow=True) and the output report them. ---
  double codedLinkFlow(unsigned int source, unsigned int target, double flow) const
  {
    if (markovTimes.empty())
      return flow;
    const double markovTime = markovTimes[source];
    return flow * (linksTakeSmallerMarkovTime ? std::min(markovTime, markovTimes[target]) : markovTime);
  }
  // fn(srcIndex, targetIndex, codedFlow), in the same order
  template <typename Fn>
  void forEachCodedLink(const StateNetwork& of, Fn&& fn) const
  {
    forEachLinkFlow(of, [&](unsigned int source, unsigned int target, double flow) {
      fn(source, target, codedLinkFlow(source, target, flow));
    });
  }
};

} // namespace infomap

#endif // NETWORK_FLOW_H_
