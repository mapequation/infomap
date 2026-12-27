/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef CLUSTER_MAP_H_
#define CLUSTER_MAP_H_

#include "InitialPartition.h"
#include "InputFile.h"

#include <cstdint>
#include <map>
#include <string>

namespace infomap {

// An initial partition that is read from a file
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

  // Of the file that was read, by its extension
  enum class Format : std::uint8_t {
    None, // Before any read
    Clu,
    Tree // Also with links, as in a .ftree file
  };

  Format format() const noexcept { return m_format; }

  //! The file the last readClusterData() call parsed; empty before any read.
  const std::string& filename() const noexcept { return m_filename; }

  const InputIdentity& identity() const noexcept { return m_identity; }

private:
  void readTree(InputFile& file, const LayerNodeToStateId* layerNodeToStateId);
  void readClu(InputFile& file, const LayerNodeToStateId* layerNodeToStateId);

  PartitionRows m_partition;
  TreePaths m_treePaths;
  Format m_format = Format::None;
  std::string m_filename;
  InputIdentity m_identity;
};

} // namespace infomap

#endif // CLUSTER_MAP_H_
