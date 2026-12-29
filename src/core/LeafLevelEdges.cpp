/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LeafLevelEdges.h"
#include "ColumnarLevel.h"

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <utility>

namespace infomap {

namespace {

  unsigned int numLinks(const IdVector<int>& start, std::ptrdiff_t leaf) { return static_cast<unsigned int>(start[leaf + 1] - start[leaf]); }

  // The links in one row, to or from the leaf nodes that start at `first`
  EdgeRange edgesOfRow(const IdVector<int>& start, const IdVector<int>& neighbour, const IdVector<double>& flow, InfoNode* first, std::ptrdiff_t leaf, std::vector<InfoEdge>& edges)
  {
    edges.clear();
    for (const auto link : rowPositions(start, leaf))
      edges.push_back({ first + neighbour[link], flow[link] });
    return { edges.data(), edges.data() + edges.size() };
  }

  void requireIncomingLinks(const ColumnarLevel& level)
  {
    if (level.inStart.empty())
      throw std::logic_error("The incoming links of the leaf nodes were not made");
  }

} // namespace

LeafLevelEdges::LeafLevelEdges(std::shared_ptr<const ColumnarLevel> level, const std::vector<InfoNode*>& leafNodes)
    : m_level(std::move(level)), m_first(leafNodes.front())
{
  if (leafNodes.size() != static_cast<std::size_t>(m_level->n))
    throw std::logic_error("The leaf nodes do not match the units of the leaf level");
}

bool LeafLevelEdges::supports(const std::vector<InfoNode*>& leafNodes) noexcept
{
  for (std::size_t i = 0; i < leafNodes.size(); ++i)
    if (leafNodes[i] != leafNodes[0] + i)
      return false;
  return !leafNodes.empty();
}

bool LeafLevelEdges::owns(const InfoNode& node) const noexcept
{
  // The modules are in other blocks of memory, where only std::less has a defined order
  const std::less<const InfoNode*> isBefore;
  return !isBefore(&node, m_first) && isBefore(&node, m_first + m_level->n);
}

unsigned int LeafLevelEdges::outDegree(const InfoNode& node) const noexcept { return numLinks(m_level->outStart, &node - m_first); }

unsigned int LeafLevelEdges::inDegree(const InfoNode& node) const
{
  requireIncomingLinks(*m_level);
  return numLinks(m_level->inStart, &node - m_first);
}

EdgeRange LeafLevelEdges::outEdges(const InfoNode& node, Scratch& scratch) const
{
  return edgesOfRow(m_level->outStart, m_level->outTarget, m_level->outFlow, m_first, &node - m_first, scratch.edges);
}

EdgeRange LeafLevelEdges::inEdges(const InfoNode& node, Scratch& scratch) const
{
  requireIncomingLinks(*m_level);
  return edgesOfRow(m_level->inStart, m_level->inTarget, m_level->inFlow, m_first, &node - m_first, scratch.edges);
}

} // namespace infomap
