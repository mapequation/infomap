/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEAF_LEVEL_EDGES_H_
#define LEAF_LEVEL_EDGES_H_

#include "EdgeScratch.h"
#include "InfoEdge.h"

#include <memory>
#include <utility>

namespace infomap {

struct ColumnarLevel;

/**
 * The edges of the leaf nodes, read from the leaf level of the columnar search.
 *
 * That level has every link of the network in its arrays. The tree needs the links only for the
 * flow of its modules and for the output, so its leaf nodes store none of their own. The edges of
 * one node are written to scratch space when asked for, in the order and with the flow that stored
 * edges have.
 */
class LeafLevelEdges {
public:
  // The units of the level have the numbers of the leaf nodes
  explicit LeafLevelEdges(std::shared_ptr<const ColumnarLevel> level) noexcept : m_level(std::move(level)) {}

  unsigned int outDegree(unsigned int leaf) const noexcept;
  unsigned int inDegree(unsigned int leaf) const noexcept;

  EdgeRange outEdges(unsigned int leaf, EdgeScratch& scratch) const;
  EdgeRange inEdges(unsigned int leaf, EdgeScratch& scratch) const;

private:
  std::shared_ptr<const ColumnarLevel> m_level;
};

} // namespace infomap

#endif // LEAF_LEVEL_EDGES_H_
