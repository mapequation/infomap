/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "VirtualLeafEdges.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace infomap {

bool VirtualLeafEdges::supports(const StateNetwork& network)
{
  // A table indexed by state id, as StateNetwork keeps for dense ids
  const auto& nodes = network.nodes();
  if (nodes.empty())
    return false;
  return nodes.maxId() / 4 < nodes.size();
}

VirtualLeafEdges::VirtualLeafEdges(std::shared_ptr<const ImplicitLinks> links, const std::vector<InfoNode*>& leafNodes, double flowScale)
    : m_links(std::move(links)), m_leaves(leafNodes), m_flowScale(flowScale)
{
  const ImplicitLinks& implicit = *m_links;
  const unsigned int numNodes = implicit.numNodes();
  if (m_leaves.size() != numNodes)
    throw std::logic_error("The leaf nodes do not match the nodes of the network's links");

  indexLeafNodes();
  listRelaxingNodes();
  m_nodeScale.reserve(numNodes);
  for (unsigned int s = 0; s < numNodes; ++s)
    m_nodeScale.push_back({ implicit.relaxFlowScale[s] + implicit.intraFlowScale[s], implicit.groupOfNode[s], implicit.hasLinks(s) });
  countEdges();
  sortLinksBySource();
}

void VirtualLeafEdges::indexLeafNodes()
{
  std::size_t numIds = 1;
  for (const InfoNode* leaf : m_leaves)
    numIds = std::max(numIds, std::size_t { leaf->stateId } + 1);
  m_leafOfStateId.assign(numIds, nullptr);
  m_indexOfStateId.assign(numIds, 0);
  for (unsigned int i = 0; i < m_leaves.size(); ++i) {
    m_leafOfStateId[m_leaves[i]->stateId] = m_leaves[i];
    m_indexOfStateId[m_leaves[i]->stateId] = i;
  }

  m_firstLeaf = m_leaves.empty() ? nullptr : m_leaves[0];
  for (unsigned int i = 0; i < m_leaves.size() && m_firstLeaf != nullptr; ++i) {
    if (m_leaves[i] != m_firstLeaf + i)
      m_firstLeaf = nullptr;
  }
}

void VirtualLeafEdges::listRelaxingNodes()
{
  const ImplicitLinks& links = *m_links;
  const auto numRelaxing = static_cast<std::size_t>(std::count_if(links.relaxScale.begin(), links.relaxScale.end(), [](double scale) { return scale != 0.0; }));
  m_relaxNodes.reserve(numRelaxing);
  m_relaxFlowScale.reserve(numRelaxing);
  m_relaxOffsets.reserve(std::size_t { links.numGroups() } + 1);
  m_relaxOffsets.push_back(0);
  for (unsigned int group = 0; group < links.numGroups(); ++group) {
    for (unsigned int i = links.groupOffsets[group]; i < links.groupOffsets[group + 1]; ++i) {
      const unsigned int s = links.groupNodes[i];
      if (links.relaxScale[s] != 0.0) {
        m_relaxNodes.push_back(s);
        m_relaxFlowScale.push_back(links.relaxFlowScale[s]);
      }
    }
    m_relaxOffsets.push_back(static_cast<unsigned int>(m_relaxNodes.size()));
  }
}

void VirtualLeafEdges::countEdges()
{
  const ImplicitLinks& links = *m_links;
  const unsigned int numNodes = links.numNodes();
  m_outDegree.reserve(numNodes);
  m_inDegree.reserve(numNodes);
  m_layerOutDegree.reserve(numNodes);
  m_layerInDegree.reserve(numNodes);
  for (unsigned int s = 0; s < numNodes; ++s) {
    // An intra-layer link u -> s carries a link from u and from the other state nodes
    // of u's physical node that relax
    unsigned int inDegree = 0;
    unsigned int layerInDegree = 0;
    for (unsigned int e = links.inOffsets[s]; e < links.inOffsets[s + 1]; ++e) {
      const unsigned int u = links.inSources[e];
      const unsigned int group = links.groupOfNode[u];
      inDegree += m_relaxOffsets[group + 1] - m_relaxOffsets[group];
      if (links.hasLinks(u)) {
        ++layerInDegree;
        if (links.relaxScale[u] == 0.0)
          ++inDegree;
      }
    }

    const auto first = links.targets.begin() + links.offsets[s];
    const auto last = links.targets.begin() + links.offsets[s + 1];
    const unsigned int numSelfLinks = links.hasLinks(s) && std::binary_search(first, last, s) ? 1 : 0;
    m_outDegree.push_back(links.outDegree(s) - numSelfLinks);
    m_inDegree.push_back(inDegree - numSelfLinks);
    m_layerOutDegree.push_back((links.hasLinks(s) ? links.intraDegree(s) : 0) - numSelfLinks);
    m_layerInDegree.push_back(layerInDegree - numSelfLinks);
    m_numEdges += m_outDegree.back();
  }
}

void VirtualLeafEdges::sortLinksBySource()
{
  // With room for a link from the node to itself, and for the one more that is written
  const unsigned int maxInDegree = m_inDegree.empty() ? 0 : *std::max_element(m_inDegree.begin(), m_inDegree.end());
  std::vector<unsigned int> sources(std::size_t { maxInDegree } + 2);
  std::vector<double> flows(sources.size());

  const unsigned int numNodes = m_links->numNodes();
  unsigned int maxLinks = 0;
  m_orderOffsets.reserve(std::size_t { numNodes } + 1);
  m_orderOffsets.push_back(0);
  for (unsigned int t = 0; t < numNodes; ++t) {
    const unsigned int numLinks = gatherLinksTo(t, sources.data(), flows.data());
    maxLinks = std::max(maxLinks, numLinks);
    m_orderOffsets.push_back(m_orderOffsets.back() + numLinks);
  }

  const auto fill = [&](auto& order) {
    using Position = typename std::remove_reference<decltype(order)>::type::value_type;
    order.reserve(m_orderOffsets.back());
    std::vector<std::uint64_t> keys; // The source in the high half, and the place in the low
    for (unsigned int t = 0; t < numNodes; ++t) {
      const unsigned int numLinks = gatherLinksTo(t, sources.data(), flows.data());
      keys.resize(numLinks);
      for (unsigned int i = 0; i < numLinks; ++i)
        keys[i] = (std::uint64_t { sources[i] } << 32) | i;
      // The state nodes of different physical nodes are different, so no source repeats
      std::sort(keys.begin(), keys.end());
      for (const auto key : keys)
        order.push_back(static_cast<Position>(key & 0xffffffffU));
    }
  };
  if (maxLinks <= std::numeric_limits<std::uint8_t>::max())
    fill(m_order8);
  else if (maxLinks <= std::numeric_limits<std::uint16_t>::max())
    fill(m_order16);
  else
    fill(m_order32);
}

unsigned int VirtualLeafEdges::gatherLinksTo(unsigned int t, unsigned int* sources, double* flows) const noexcept
{
  const ImplicitLinks& links = *m_links;
  unsigned int numLinks = 0;
  for (unsigned int e = links.inOffsets[t]; e < links.inOffsets[t + 1]; ++e) {
    const unsigned int u = links.inSources[e];
    const double weight = links.inWeights[e];
    const NodeScale& source = m_nodeScale[u];
    // Written in any case and kept by the count, for a loop without a branch on the data
    sources[numLinks] = u;
    flows[numLinks] = source.ownFlow * weight;
    numLinks += source.hasLinks;
    for (unsigned int i = m_relaxOffsets[source.group]; i < m_relaxOffsets[source.group + 1]; ++i) {
      sources[numLinks] = m_relaxNodes[i];
      flows[numLinks] = m_relaxFlowScale[i] * weight;
      numLinks += m_relaxNodes[i] != u;
    }
  }
  return numLinks;
}

template <typename Position>
InfoEdge* VirtualLeafEdges::writeBySource(const Position* order, unsigned int numLinks, unsigned int t, const Scratch& scratch, InfoEdge* edge) const noexcept
{
  const unsigned int* sources = scratch.sources.data();
  const double* flows = scratch.flows.data();
  const double flowScale = m_flowScale;
  for (unsigned int i = 0; i < numLinks; ++i) {
    const unsigned int place = order[i];
    const unsigned int s = sources[place];
    // A self-link changes no enter or exit flow of a module
    *edge = { leaf(s), flows[place] * flowScale };
    edge += s != t;
  }
  return edge;
}

InfoEdge* VirtualLeafEdges::makeRoom(Scratch& scratch, std::size_t numEdges)
{
  // One edge more than the node has: an edge is written before it is known to be kept
  auto& edges = scratch.edges;
  if (edges.size() < numEdges + 1)
    edges.resize(std::max(numEdges + 1, 2 * edges.size()));
  return edges.data();
}

InfoNode::edge_iterator_wrapper VirtualLeafEdges::wrap(Scratch& scratch, InfoEdge* end, std::size_t numEdges)
{
  InfoEdge* first = scratch.edges.data();
  if (end != first + numEdges)
    throw std::logic_error("The edges made for a leaf node do not match its degree");
  return { first, end };
}

InfoNode::edge_iterator_wrapper VirtualLeafEdges::outEdges(const InfoNode& node, Scratch& scratch, Scope scope) const
{
  const unsigned int s = m_indexOfStateId[node.stateId];
  const unsigned int numEdges = scope == Scope::All ? m_outDegree[s] : m_layerOutDegree[s];
  InfoEdge* edge = makeRoom(scratch, numEdges);
  const double flowScale = m_flowScale;
  const auto addEdge = [&](unsigned int t, double, double flow) {
    // A self-link changes no enter or exit flow of a module
    *edge = { leaf(t), flow * flowScale };
    edge += t != s;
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
  const unsigned int numEdges = scope == Scope::All ? m_inDegree[t] : m_layerInDegree[t];
  InfoEdge* edge = makeRoom(scratch, numEdges);

  if (scope == Scope::WithinLayer) {
    // The links to the node from its own layer are the intra-layer links to it
    const ImplicitLinks& links = *m_links;
    const double flowScale = m_flowScale;
    for (unsigned int e = links.inOffsets[t]; e < links.inOffsets[t + 1]; ++e) {
      const unsigned int u = links.inSources[e];
      const NodeScale& source = m_nodeScale[u];
      *edge = { leaf(u), source.ownFlow * links.inWeights[e] * flowScale };
      edge += source.hasLinks && u != t;
    }
    return wrap(scratch, edge, numEdges);
  }

  const std::size_t numLinks = m_orderOffsets[t + 1] - m_orderOffsets[t];
  if (scratch.sources.size() < numLinks + 1) {
    scratch.sources.resize(std::max(numLinks + 1, 2 * scratch.sources.size()));
    scratch.flows.resize(scratch.sources.size());
  }
  const unsigned int found = gatherLinksTo(t, scratch.sources.data(), scratch.flows.data());
  if (found != numLinks)
    throw std::logic_error("The links to a leaf node do not match the order kept for them");
  const std::size_t first = m_orderOffsets[t];
  if (!m_order8.empty()) {
    edge = writeBySource(m_order8.data() + first, found, t, scratch, edge);
  } else if (!m_order16.empty()) {
    edge = writeBySource(m_order16.data() + first, found, t, scratch, edge);
  } else {
    edge = writeBySource(m_order32.data() + first, found, t, scratch, edge);
  }
  return wrap(scratch, edge, numEdges);
}

} // namespace infomap
