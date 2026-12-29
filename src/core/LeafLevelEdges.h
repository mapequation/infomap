/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEAF_LEVEL_EDGES_H_
#define LEAF_LEVEL_EDGES_H_

#include "InfoEdge.h"
#include "InfoNode.h"
#include "VirtualLeafEdges.h"

#include <memory>
#include <vector>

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
  using Scratch = VirtualLeafEdges::Scratch;

  // The units of the level are the leaf nodes, in the same order
  LeafLevelEdges(std::shared_ptr<const ColumnarLevel> level, const std::vector<InfoNode*>& leafNodes);

  // Whether the leaf nodes lie side by side in memory, as the number of a node is its place there
  static bool supports(const std::vector<InfoNode*>& leafNodes) noexcept;

  // Whether the node is one of the leaf nodes, and not a module
  bool owns(const InfoNode& node) const noexcept;

  const std::shared_ptr<const ColumnarLevel>& level() const noexcept { return m_level; }

  unsigned int outDegree(const InfoNode& node) const noexcept;
  unsigned int inDegree(const InfoNode& node) const noexcept;

  // Valid until the scratch space is used again
  EdgeRange outEdges(const InfoNode& node, Scratch& scratch) const;
  EdgeRange inEdges(const InfoNode& node, Scratch& scratch) const;

private:
  std::shared_ptr<const ColumnarLevel> m_level;
  InfoNode* m_first;
};

} // namespace infomap

#endif // LEAF_LEVEL_EDGES_H_
