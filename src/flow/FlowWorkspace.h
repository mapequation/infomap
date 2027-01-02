/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_WORKSPACE_H_
#define FLOW_WORKSPACE_H_

#include "FlowIteration.h"
#include "FlowLinks.h"
#include "NetworkFlow.h"
#include "../network/ImplicitLinks.h"
#include "../network/StateNetwork.h"
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace infomap {

struct Config;

namespace flow {

  /**
   * What a flow model works on: the links and the nodes of the network, in arrays that are fast to
   * go through. A model turns the weights in them into flow.
   */
  struct FlowWorkspace {
    // Without links, which readLinks() adds. A network in factored form goes without them.
    explicit FlowWorkspace(const StateNetwork&);

    // Orders the nodes, reads the links in that order and finds the dangling nodes
    void readLinks(const StateNetwork&, const Config&);

    // The physical node of each node, by position in the vectors below
    std::vector<unsigned int> physicalIds(const StateNetwork&) const;

    // Let the teleportation land on the nodes by their weight
    void teleportToNodeWeights(const StateNetwork&);
    void describeTeleportation(const Config&);

    // Begin a step of a power iteration: make next the flow that teleports into each node, which is
    // the share alpha of all flow, and the rest of the flow of the dangling nodes. Returns the flow
    // of the dangling nodes.
    double startStep(double alpha, double beta, std::vector<double>& next) const;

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
    std::vector<FlowLink> flowLinks;
    //! Instead of them, for links in factored form
    std::shared_ptr<ImplicitLinks::FlowScales> factoredLinkFlow;
    //! If the teleportation lands by what the nodes remember, with the nodes by their index in the network
    std::shared_ptr<const MemoryTeleportation> memoryTeleportation;

    // For the summary
    std::string method;
    std::string teleportation;
    std::vector<std::string> notes;
    FlowConvergence convergence;

  private:
    void orderNodes(const StateNetwork&, const Config&);
    void addLinks(const StateNetwork&, const Config&);
    void findDanglingNodes(const StateNetwork&, const Config&);
  };

} // namespace flow
} // namespace infomap

#endif // FLOW_WORKSPACE_H_
