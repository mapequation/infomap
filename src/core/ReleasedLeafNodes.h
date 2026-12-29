/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RELEASED_LEAF_NODES_H_
#define RELEASED_LEAF_NODES_H_

#include "InfoNode.h"

#include <memory>
#include <vector>

namespace infomap {

struct ColumnarLevel;
class ModuleTree;

/**
 * Gives back the memory of the leaf nodes of a tree until restore() makes them again.
 *
 * The columnar search works on its leaf level, and has no use for the nodes until it makes a tree of
 * the result. They take ~200 bytes each, more than anything else that a search has. The flow of a
 * node is in the leaf level, so only its ids and a few other values are kept here.
 *
 * Nobody may use a node of the tree in the meantime, and pointers to them are not valid afterwards.
 * If an error ends the search, the nodes are made again when this goes out of scope.
 */
class ReleasedLeafNodes {
public:
  // Only for a tree without modules that reads its edges from the leaf level of a columnar search,
  // and where no node has data of its own out-of-line
  static bool supports(const ModuleTree& tree) noexcept;

  // Whether the memory goes back to the system. In a library, glibc keeps freed blocks of up to 32 MB
  // in the process, and what is allocated next can then end up beside them. So a small network
  // would take more memory, and not less.
  static bool isWorthwhile(const ModuleTree& tree) noexcept;

  explicit ReleasedLeafNodes(ModuleTree& tree);
  // As restore(), but if there is no memory for the nodes the tree is left without them
  ~ReleasedLeafNodes();

  // Only the first call does anything
  void restore();

  ReleasedLeafNodes(const ReleasedLeafNodes&) = delete;
  ReleasedLeafNodes& operator=(const ReleasedLeafNodes&) = delete;

private:
  void makeNodes(const std::shared_ptr<const ColumnarLevel>& level);

  struct Ids {
    unsigned int state, physical, layer;
    bool isDangling;
  };
  struct Teleportation {
    double flow, weight;
  };

  ModuleTree& m_tree;
  std::shared_ptr<const ColumnarLevel> m_level; // Null when the nodes are back
  std::vector<Ids> m_ids;
  // Empty if no node has any
  std::vector<Teleportation> m_teleportation;
  std::vector<ObjectiveData> m_objectiveData;
};

} // namespace infomap

#endif // RELEASED_LEAF_NODES_H_
