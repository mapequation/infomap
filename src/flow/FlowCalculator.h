/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_CALCULATOR_H_
#define FLOW_CALCULATOR_H_

#include "FlowCalculatorIteration.h"
#include "FlowCalculatorLinks.h"

#include <limits>
#include <string>
#include <vector>

namespace infomap {

struct Config;
class StateNetwork;

/**
 * Calculate flow on network based on different flow models
 */
class FlowCalculator {
public:
  FlowCalculator(StateNetwork&, const Config&);

private:
  struct FlowSums {
    double node = 0.0;
    double link = 0.0;
  };

  // The steps of a calculation, in order. calcFlow returns whether the node flow is still
  // to be normalized.
  void orderNodes(const StateNetwork&, const Config&);
  void readLinks(StateNetwork&, const Config&);
  void findDanglingNodes(const StateNetwork&, const Config&);
  bool calcFlow(const StateNetwork&, const Config&);
  void finalize(StateNetwork&, const Config&, bool normalizeNodeFlow) noexcept;

  // The flow models. Those that can throw are not noexcept: a throw escaping a noexcept
  // function calls std::terminate rather than reaching Infomap's error handler.
  void calcFlowOfDirectedModel(const StateNetwork&, const Config&);
  void calcUndirectedFlow() noexcept;
  void calcDirdirFlow(const Config&) noexcept;
  void calcRawdirFlow() noexcept;
  void usePrecomputedFlow(const StateNetwork&, const Config&);
  void calcDirectedFlow(const StateNetwork&, const Config&) noexcept;
  // The flow of the directed model, for links listed one by one or kept in factored form
  template <typename Links>
  void calcDirectedFlow(const StateNetwork&, const Config&, Links links) noexcept;
  // Sets up and runs calcDirectedFlow on links in factored form (ImplicitLinks)
  void calcDirectedImplicitFlow(StateNetwork&, const Config&);
  void calcDirectedRelaxToSelfFlow(const StateNetwork&, const Config&) noexcept;
  void calcDirectedBipartiteFlow(const StateNetwork&, const Config&) noexcept;
  void calcDirectedRegularizedFlow(const StateNetwork&, const Config&) noexcept;
  void calcUndirectedRegularizedFlow(const StateNetwork&, const Config&) noexcept;
  void calcDirectedRegularizedMultilayerFlow(const StateNetwork&, const Config&);
  void calcUndirectedRegularizedMultilayerFlow(const StateNetwork&, const Config&);

  // The parts of finalize()
  // Move the flow of the feature nodes to the ordinary nodes; false if they keep it
  bool adjustBipartiteFlow(const Config&);
  void relayInterLayerFlow(const StateNetwork&);
  FlowSums writeFlow(StateNetwork&, const Config&);
  void calcEnterExitFlow(const StateNetwork&, const Config&);
  void calcRegularizedEnterExitFlow(const StateNetwork&, const Config&);
  void printSummary(const Config&, const FlowSums&) const;

  void addFlowNote(const std::string& note);
  void describeTeleportation(const Config&);
  void recordIteration(const detail::FlowIteration&) noexcept;

  // The physical node of each node, by position in the vectors below
  std::vector<unsigned int> physicalIds(const StateNetwork&) const;

  // Set where the teleportation lands: on nodes by their weight, or by that of their links. The
  // last two are for the walks that take two steps in one.
  void teleportToNodeWeights(const StateNetwork&);
  void teleportToRelaxingLinks(const std::vector<char>& isInterLayer, bool toTargets);
  void teleportToPrimaryNodes(const StateNetwork&, const Config&);

  void setUniformFlow();

  // End a step of a power iteration: make next the node flow, normalized if its total is
  // off, and return the L1 change over the first numCodedNodes nodes. Throws if the total
  // is off by more than maxImbalance.
  double advanceFlow(const std::vector<double>& next, unsigned int numCodedNodes, unsigned int iteration, const char* name, double maxImbalance = std::numeric_limits<double>::infinity());

  double accumulateDanglingRank() const noexcept;

  //! Call fn(node, nodeIndex) for each node, with its position in the vectors below.
  template <typename NodeMap, typename Fn>
  void forEachNode(const NodeMap& nodes, Fn&& fn) const
  {
    auto nodeIndex = nodeIndices.cbegin();
    for (const auto& node : nodes)
      fn(node.second, *nodeIndex++);
  }

  unsigned int numNodes;
  //! One past the last dangling node, for the directed model's dangling-first
  //! ordering. Zero when that ordering was not applied -- see danglingIndices.
  unsigned int nonDanglingStartIndex = 0;
  unsigned int bipartiteStartIndex = 0;
  unsigned int bipartiteLinkStartIndex = 0;

  double sumLinkWeight = 0;
  double sumWeightedDegree = 0;
  double sumTeleFlow = 0;

  //! The position of each node in the vectors below, by its index in the network, which
  //! is its rank in id order.
  std::vector<unsigned int> nodeIndices;
  std::vector<double> nodeFlow;
  std::vector<double> nodeTeleportWeights;
  std::vector<double> nodeTeleportFlow;
  std::vector<double> enterFlow;
  std::vector<double> exitFlow;
  std::vector<double> sumLinkOutWeight;
  std::vector<unsigned int> nodeOutDegree;
  //! Positions of the dangling nodes when they are not a prefix of nodeFlow.
  //! Bipartite input keeps the network's node order, because the feature side is
  //! identified by an index range, so the dangling-first ordering is unavailable.
  std::vector<unsigned int> danglingIndices;
  using FlowLink = detail::FlowLink;
  std::vector<FlowLink> flowLinks;
  //! The flow each node sends and receives along links in factored form, which have
  //! no entry in flowLinks. Empty for links stored one by one.
  std::vector<double> implicitLinkExitFlow;
  std::vector<double> implicitLinkEnterFlow;

  std::string m_flowMethod;
  std::string m_teleportation;
  std::vector<std::string> m_flowNotes;
  bool m_haveIteration = false;
  detail::FlowIteration m_iteration;
};

inline void calculateFlow(StateNetwork& network, const Config& config)
{
  FlowCalculator(network, config);
}

} // namespace infomap

#endif // FLOW_CALCULATOR_H_
