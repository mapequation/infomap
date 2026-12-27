/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef CLUSTER_MAP_H_
#define CLUSTER_MAP_H_

#include "InputFile.h"

#include <cstdint>
#include <string>
#include <map>
#include <vector>

namespace infomap {

using Path = std::vector<unsigned int>; // 1-based indexing

using NodePath = std::pair<unsigned int, Path>;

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

// What a clu file's repeated node ids amounted to. A clu file has one row per
// node, so a repeat means the file is not a partition of the network it is being
// applied to: the reader keeps whichever row it saw last and the earlier module
// assignments are gone. The physical clu of a higher-order network is the case
// that matters -- it has one row per (physical node, module) pair, so overlapping
// modules make its ids repeat by construction (#1039).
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
// InfomapBase::resolvePartition. Rows may repeat a node; the last row wins.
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

class ClusterMap {
public:
  // The state id of each physical node in each layer
  using LayerNodeToStateId = std::map<unsigned int, std::map<unsigned int, unsigned int>>;

  // Reads a .clu, .tree or .ftree file. The flow column is checked but not kept: the flow
  // comes from the network. With `layerNodeToStateId`, the rows are of a multilayer network.
  void readClusterData(const std::string& filename, const LayerNodeToStateId* layerNodeToStateId = nullptr);

  // The rows of a clu file, in file order. A multilayer clu is already resolved
  // to state ids, skipping the rows the network does not have.
  const PartitionRows& partition() const noexcept { return m_partition; }

  const TreePaths& treePaths() const noexcept { return m_treePaths; }

  const std::string& extension() const noexcept { return m_extension; }

  //! The file the last readClusterData() call parsed; empty before any read.
  const std::string& filename() const noexcept { return m_filename; }

  const InputIdentity& identity() const noexcept { return m_identity; }

  TreeLeafIdType treeLeafIdType() const noexcept { return m_treeLeafIdType; }

  // Only ever non-empty for a clu file. The tree reader has its own report for the
  // same situation, which it can make more precise because a tree row carries a
  // path it can pair with a state id -- see normalizeTreePaths.
private:
  void readTree(InputFile& file, const LayerNodeToStateId* layerNodeToStateId);
  void readClu(InputFile& file, const LayerNodeToStateId* layerNodeToStateId);

  PartitionRows m_partition;
  TreePaths m_treePaths;
  std::string m_extension;
  std::string m_filename;
  InputIdentity m_identity;
  bool m_hasTreeLeafIdType = false;
  TreeLeafIdType m_treeLeafIdType = TreeLeafIdType::physical;
};

} // namespace infomap

#endif // CLUSTER_MAP_H_
