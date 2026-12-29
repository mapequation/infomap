/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef VIRTUAL_LEAF_EDGES_H_
#define VIRTUAL_LEAF_EDGES_H_

#include "InfoEdge.h"
#include "InfoNode.h"
#include "../network/StateNetwork.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace infomap {

/**
 * The edges between the leaf nodes of a network whose links are in factored form
 * (StateNetwork::ImplicitLinks), made when asked for instead of stored.
 *
 * A multilayer network with relaxation has the number of intra-layer links times the
 * number of layers as links between its state nodes. Stored as edges they take most of
 * the memory of a run. Here the leaf nodes have no edges of their own: the edges of one
 * node are written to scratch space from the factored form, in the order and with the
 * flow that edges built from StateNetwork::forEachLink() have, so a search reads the
 * same network either way.
 *
 * A search that keeps every module within one layer needs only the edges within the
 * layers, which are the intra-layer links (Scope::WithinLayer).
 */
class VirtualLeafEdges {
public:
  using ImplicitLinks = StateNetwork::ImplicitLinks;

  // Which edges of a node to make: all of them, or those to and from its own layer
  enum class Scope : std::uint8_t { All,
                                    WithinLayer };

  // Where the edges of one node are written. They are valid until its next use. It has
  // room for the node with most edges so far. The links to a node are gathered here in
  // the order the factored form gives them, before they are written by source.
  struct Scratch {
    std::vector<InfoEdge> edges;
    std::vector<unsigned int> sources;
    std::vector<double> flows;
  };

  // The leaf nodes in the order of the network's nodes. flowScale multiplies the flow
  // of every link.
  VirtualLeafEdges(std::shared_ptr<const ImplicitLinks> links, const std::vector<InfoNode*>& leafNodes, double flowScale);

  // Whether the leaf nodes of the network can be found by state id in a table
  static bool supports(const StateNetwork& network);

  // Whether the node is one of the leaf nodes, and not a module or a copy of a leaf node
  // in a sub-network, which have edges of their own
  bool owns(const InfoNode& node) const noexcept
  {
    return node.stateId < m_leafOfStateId.size() && m_leafOfStateId[node.stateId] == &node;
  }

  // Without self-links, as the stored edges are
  unsigned int outDegree(const InfoNode& node, Scope scope = Scope::All) const noexcept
  {
    const unsigned int index = m_indexOfStateId[node.stateId];
    return scope == Scope::All ? m_outDegree[index] : m_layerOutDegree[index];
  }
  unsigned int inDegree(const InfoNode& node, Scope scope = Scope::All) const noexcept
  {
    const unsigned int index = m_indexOfStateId[node.stateId];
    return scope == Scope::All ? m_inDegree[index] : m_layerInDegree[index];
  }

  // The edges from the node by ascending target, and to it by ascending source
  EdgeRange outEdges(const InfoNode& node, Scratch& scratch, Scope scope = Scope::All) const;
  EdgeRange inEdges(const InfoNode& node, Scratch& scratch, Scope scope = Scope::All) const;

  // Call fn(target, flow) for each edge from the leaf node with the index, by ascending target,
  // and fn(source, flow) for each edge to it, in no certain order
  template <typename Fn>
  void forEachLinkFrom(unsigned int s, Fn&& fn) const
  {
    m_links->forEachLinkFrom(s, [&](unsigned int t, double, double flow) {
      if (t != s)
        fn(t, flow * m_flowScale);
    });
  }
  template <typename Fn>
  void forEachLinkTo(unsigned int t, Scratch& scratch, Fn&& fn) const
  {
    const unsigned int numLinks = gatherLinksTo(t, scratch);
    for (unsigned int i = 0; i < numLinks; ++i) {
      if (scratch.sources[i] != t)
        fn(scratch.sources[i], scratch.flows[i] * m_flowScale);
    }
  }

private:
  // The parts of the constructor, in the order they need each other
  void indexLeafNodes();
  void listRelaxingNodes();
  void countEdges();
  void sortLinksBySource();

  // Room for the edges of a node, and the edges written there
  static InfoEdge* makeRoom(Scratch& scratch, std::size_t numEdges);
  static EdgeRange wrap(Scratch& scratch, InfoEdge* end, std::size_t numEdges);

  // Write the source and the flow of each link to the node, in the order of the
  // intra-layer links that carry them, and return their number. An intra-layer link
  // u -> t carries a link to t from u and from every state node of u's physical node
  // that relaxes. There is room for one link more than is written.
  unsigned int gatherLinksTo(unsigned int t, unsigned int* sources, double* flows) const noexcept;
  // The same to the scratch space, which is made large enough
  unsigned int gatherLinksTo(unsigned int t, Scratch& scratch) const;

  // Write the gathered links by ascending source, in the given order, as edges
  template <typename Position>
  InfoEdge* writeBySource(const Position* order, unsigned int numLinks, unsigned int t, const Scratch& scratch, InfoEdge* edge) const noexcept;

  // What the edges to a node are made from, kept in one place for each state node and
  // each physical node, so that making them reads few places in memory
  struct NodeScale {
    double ownFlow; // of the flow on the node's links to its own layer
    unsigned int group;
    bool hasLinks;
  };

  InfoNode* leaf(unsigned int index) const noexcept { return m_firstLeaf != nullptr ? m_firstLeaf + index : m_leaves[index]; }

  std::shared_ptr<const ImplicitLinks> m_links;
  std::vector<InfoNode*> m_leaves; // by node index
  // Set where the leaf nodes lie one after the other in memory, as they do from a pool
  // that is reserved for them. The node of an index is then found without the table.
  InfoNode* m_firstLeaf = nullptr;
  std::vector<NodeScale> m_nodeScale; // by node index
  // The state nodes of each physical node that relax, by ascending index, each with the
  // scale of the flow on the links it relaxes to
  std::vector<unsigned int> m_relaxOffsets;
  std::vector<unsigned int> m_relaxNodes;
  std::vector<double> m_relaxFlowScale;
  // The gathered links to each node by ascending source, as their places among them. The
  // sources of a node's links are the same each time, so they are sorted once. Kept in
  // the narrowest of the three that holds the places of the node with most links.
  std::vector<std::size_t> m_orderOffsets;
  std::vector<std::uint8_t> m_order8;
  std::vector<std::uint16_t> m_order16;
  std::vector<std::uint32_t> m_order32;
  std::vector<const InfoNode*> m_leafOfStateId;
  std::vector<unsigned int> m_indexOfStateId;
  std::vector<unsigned int> m_outDegree;
  std::vector<unsigned int> m_inDegree;
  std::vector<unsigned int> m_layerOutDegree;
  std::vector<unsigned int> m_layerInDegree;
  double m_flowScale = 1.0;
};

} // namespace infomap

#endif // VIRTUAL_LEAF_EDGES_H_
