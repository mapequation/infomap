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
#include "StateNetwork.h"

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
  // room for the node with most edges so far, and a pointer to each place for an edge.
  struct Scratch {
    std::vector<InfoEdge> edges;
    std::vector<InfoEdge*> pointers;
    std::vector<ImplicitLinks::Link> row;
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
  InfoNode::edge_iterator_wrapper outEdges(const InfoNode& node, Scratch& scratch, Scope scope = Scope::All) const;
  InfoNode::edge_iterator_wrapper inEdges(const InfoNode& node, Scratch& scratch, Scope scope = Scope::All) const;

  // The number of edges, without self-links
  unsigned long long numEdges() const noexcept { return m_numEdges; }

private:
  // Room for the edges of a node, and the edges written there
  static InfoEdge* makeRoom(Scratch& scratch, std::size_t numEdges, InfoNode& node);
  static InfoNode::edge_iterator_wrapper wrap(Scratch& scratch, const InfoEdge* end, std::size_t numEdges);

  std::shared_ptr<const ImplicitLinks> m_links;
  std::vector<InfoNode*> m_leaves; // by node index
  std::vector<const InfoNode*> m_leafOfStateId;
  std::vector<unsigned int> m_indexOfStateId;
  std::vector<unsigned int> m_outDegree;
  std::vector<unsigned int> m_inDegree;
  std::vector<unsigned int> m_layerOutDegree;
  std::vector<unsigned int> m_layerInDegree;
  double m_flowScale = 1.0;
  unsigned long long m_numEdges = 0;
};

} // namespace infomap

#endif // VIRTUAL_LEAF_EDGES_H_
