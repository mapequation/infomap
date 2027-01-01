/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INITIAL_PARTITION_H_
#define INITIAL_PARTITION_H_

#include <cstddef>
#include <cstdint>
#include <vector>

namespace infomap {

using Path = std::vector<unsigned int>; // 1-based indexing

// Where a leaf node is in the tree
struct NodePath {
  unsigned int nodeId = 0; // The state id
  Path path;
};

using NodePaths = std::vector<NodePath>;

enum class TreeLeafIdType : std::uint8_t {
  physical,
  state,
};

struct TreePath {
  unsigned int nodeId = 0; // Either a physical id or a state id, see idType
  Path path;
  TreeLeafIdType idType = TreeLeafIdType::physical;
};

using TreePaths = std::vector<TreePath>;

// The rows of a partition that repeat a node. A partition has one row for each node, and of several
// the last is kept. The physical .clu file of a higher-order network has them by design, one for
// each module that the node is in.
struct DuplicateClusterIds {
  unsigned int rows = 0; // repeated rows, whether or not they changed anything
  unsigned int ids = 0; // distinct node ids seen more than once
  unsigned int exampleId = 0; // the worst one, named in the warning
  unsigned int maxRowsForOneId = 0; // how many rows that id had

  // Repeats that actually changed the id's module. A file can repeat a row
  // verbatim, and then nothing is replaced and the partition it describes is the
  // one the reader ends up with -- so only these justify saying the result is not
  // the file's partition.
  unsigned int conflictingRows = 0;
  unsigned int conflictingIds = 0;

  bool any() const noexcept { return rows > 0; }
  bool anyConflicting() const noexcept { return conflictingRows > 0; }
};

// An initial partition as parallel id arrays: row i puts node nodeIds[i] in
// module moduleIds[i]. With layerIds, row i is instead the physical node
// (layerIds[i], nodeIds[i]) of a multilayer network, resolved to its state id
// once the network is built. The one form an initial partition takes, read from
// a clu file or set from any binding, so every source has one consumer:
// resolvePartition. Rows may repeat a node; the last row wins.
struct PartitionRows {
  std::vector<unsigned int> layerIds; // empty, or one per row
  std::vector<unsigned int> nodeIds;
  std::vector<unsigned int> moduleIds;

  std::size_t size() const noexcept { return nodeIds.size(); }
  bool empty() const noexcept { return nodeIds.empty(); }
  bool hasLayers() const noexcept { return !layerIds.empty(); }
  void clear() noexcept
  {
    layerIds.clear();
    nodeIds.clear();
    moduleIds.clear();
  }
};

} // namespace infomap

#endif // INITIAL_PARTITION_H_
