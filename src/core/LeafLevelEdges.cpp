/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LeafLevelEdges.h"
#include "IdVector.h"
#include "columnar/ColumnarLevel.h"

#include <cstddef>
#include <vector>

namespace infomap {

namespace {

  unsigned int numLinks(const IdVector<int>& start, std::ptrdiff_t leaf) { return static_cast<unsigned int>(start[leaf + 1] - start[leaf]); }

  // The links in one row, to or from a leaf node
  EdgeRange edgesOfRow(const IdVector<int>& start, const IdVector<int>& neighbour, const IdVector<double>& flow, std::ptrdiff_t leaf, std::vector<InfoEdge>& edges)
  {
    edges.clear();
    for (const auto link : rowPositions(start, leaf))
      edges.push_back({ static_cast<unsigned int>(neighbour[link]), flow[link] });
    return { edges.data(), edges.data() + edges.size() };
  }

} // namespace

unsigned int LeafLevelEdges::outDegree(unsigned int leaf) const noexcept { return numLinks(m_level->outStart, leaf); }

unsigned int LeafLevelEdges::inDegree(unsigned int leaf) const noexcept { return numLinks(m_level->inStart, leaf); }

EdgeRange LeafLevelEdges::outEdges(unsigned int leaf, EdgeScratch& scratch) const
{
  return edgesOfRow(m_level->outStart, m_level->outTarget, m_level->outFlow, leaf, scratch.edges);
}

EdgeRange LeafLevelEdges::inEdges(unsigned int leaf, EdgeScratch& scratch) const
{
  return edgesOfRow(m_level->inStart, m_level->inTarget, m_level->inFlow, leaf, scratch.edges);
}

} // namespace infomap
