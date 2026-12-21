/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "VirtualLeafEdges.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace infomap {

bool VirtualLeafEdges::supports(const StateNetwork& network)
{
  // A table indexed by state id, as StateNetwork keeps for dense ids
  const auto& nodes = network.nodes();
  if (nodes.empty())
    return false;
  const unsigned int maxId = nodes.rbegin()->first;
  return maxId / 4 < nodes.size();
}

VirtualLeafEdges::VirtualLeafEdges(std::shared_ptr<const ImplicitLinks> links, const std::vector<InfoNode*>& leafNodes, double flowScale)
    : m_links(std::move(links)), m_leaves(leafNodes), m_flowScale(flowScale)
{
  const ImplicitLinks& implicit = *m_links;
  const unsigned int numNodes = implicit.numNodes();
  if (m_leaves.size() != numNodes)
    throw std::logic_error("The leaf nodes do not match the nodes of the network's links");

  unsigned int maxId = 0;
  for (const InfoNode* leaf : m_leaves)
    maxId = std::max(maxId, leaf->stateId);
  m_leafOfStateId.assign(static_cast<std::size_t>(maxId) + 1, nullptr);
  m_indexOfStateId.assign(static_cast<std::size_t>(maxId) + 1, 0);
  for (unsigned int i = 0; i < numNodes; ++i) {
    m_leafOfStateId[m_leaves[i]->stateId] = m_leaves[i];
    m_indexOfStateId[m_leaves[i]->stateId] = i;
  }

  // The number of state nodes of each physical node that relax to its other layers
  std::vector<unsigned int> numRelaxing(implicit.numGroups(), 0);
  for (unsigned int s = 0; s < numNodes; ++s) {
    if (implicit.relaxScale[s] != 0.0)
      ++numRelaxing[implicit.groupOfNode[s]];
  }

  m_outDegree.assign(numNodes, 0);
  m_inDegree.assign(numNodes, 0);
  m_layerOutDegree.assign(numNodes, 0);
  m_layerInDegree.assign(numNodes, 0);
  for (unsigned int s = 0; s < numNodes; ++s) {
    unsigned int outDegree = implicit.outDegree(s);
    unsigned int layerOutDegree = implicit.hasLinks(s) ? implicit.intraDegree(s) : 0;
    const auto first = implicit.targets.begin() + implicit.offsets[s];
    const auto last = implicit.targets.begin() + implicit.offsets[s + 1];
    const bool hasSelfLink = implicit.hasLinks(s) && std::binary_search(first, last, s);
    if (hasSelfLink) {
      --outDegree;
      --layerOutDegree;
    }
    m_outDegree[s] = outDegree;
    m_layerOutDegree[s] = layerOutDegree;
    m_numEdges += outDegree;

    // An intra-layer link u -> s carries a link from u and from the other state nodes
    // of u's physical node that relax
    unsigned int inDegree = 0;
    unsigned int layerInDegree = 0;
    for (unsigned int e = implicit.inOffsets[s]; e < implicit.inOffsets[s + 1]; ++e) {
      const unsigned int u = implicit.inSources[e];
      inDegree += numRelaxing[implicit.groupOfNode[u]];
      if (implicit.relaxScale[u] == 0.0 && implicit.hasLinks(u))
        ++inDegree;
      if (implicit.hasLinks(u))
        ++layerInDegree;
    }
    if (hasSelfLink) {
      --inDegree;
      --layerInDegree;
    }
    m_inDegree[s] = inDegree;
    m_layerInDegree[s] = layerInDegree;
  }
}

InfoEdge* VirtualLeafEdges::makeRoom(Scratch& scratch, std::size_t numEdges, InfoNode& node)
{
  // The scratch space keeps its edges, so the pointers to them are written when it
  // grows and not for every node
  auto& edges = scratch.edges;
  if (edges.size() < numEdges) {
    edges.resize(std::max(numEdges, 2 * edges.size()), InfoEdge(node, node, 0.0, 0.0));
    auto& pointers = scratch.pointers;
    pointers.resize(edges.size());
    for (std::size_t i = 0; i < pointers.size(); ++i)
      pointers[i] = &edges[i];
  }
  return edges.data();
}

InfoNode::edge_iterator_wrapper VirtualLeafEdges::wrap(Scratch& scratch, const InfoEdge* end, std::size_t numEdges)
{
  if (end != scratch.edges.data() + numEdges)
    throw std::logic_error("The edges made for a leaf node do not match its degree");
  return { scratch.pointers.begin(), scratch.pointers.begin() + static_cast<std::ptrdiff_t>(numEdges) };
}

InfoNode::edge_iterator_wrapper VirtualLeafEdges::outEdges(const InfoNode& node, Scratch& scratch, Scope scope) const
{
  const unsigned int s = m_indexOfStateId[node.stateId];
  InfoNode* source = m_leaves[s];
  const unsigned int numEdges = scope == Scope::All ? m_outDegree[s] : m_layerOutDegree[s];
  InfoEdge* edge = makeRoom(scratch, numEdges, *source);
  const double flowScale = m_flowScale;
  InfoNode* const* leaves = m_leaves.data();
  const auto addEdge = [&](unsigned int t, double weight, double flow) {
    // A self-link changes no enter or exit flow of a module
    if (t != s) {
      edge->data.weight = weight;
      edge->data.flow = flow * flowScale;
      edge->source = source;
      edge->target = leaves[t];
      ++edge;
    }
  };
  if (scope == Scope::All) {
    m_links->forEachLinkFrom(s, addEdge);
  } else {
    m_links->forEachLayerLinkFrom(s, addEdge);
  }
  return wrap(scratch, edge, numEdges);
}

InfoNode::edge_iterator_wrapper VirtualLeafEdges::inEdges(const InfoNode& node, Scratch& scratch, Scope scope) const
{
  const unsigned int t = m_indexOfStateId[node.stateId];
  InfoNode* target = m_leaves[t];
  const unsigned int numEdges = scope == Scope::All ? m_inDegree[t] : m_layerInDegree[t];
  InfoEdge* edge = makeRoom(scratch, numEdges, *target);
  const double flowScale = m_flowScale;
  InfoNode* const* leaves = m_leaves.data();
  const auto addEdge = [&](unsigned int s, double weight, double flow) {
    if (s != t) {
      edge->data.weight = weight;
      edge->data.flow = flow * flowScale;
      edge->source = leaves[s];
      edge->target = target;
      ++edge;
    }
  };
  if (scope == Scope::All) {
    m_links->forEachLinkTo(t, scratch.row, addEdge);
  } else {
    m_links->forEachLayerLinkTo(t, addEdge);
  }
  return wrap(scratch, edge, numEdges);
}

} // namespace infomap
