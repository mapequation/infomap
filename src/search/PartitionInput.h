/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PARTITION_INPUT_H_
#define PARTITION_INPUT_H_

#include "../network/ClusterMap.h"
#include "../network/InitialPartition.h"

#include <unordered_map>
#include <vector>

namespace infomap {

class InfoNode;
class PartitionSearch;

// A partition resolved against the leaf nodes: a module index for each, ready for
// PartitionSearch::initPartition(). It depends on the partition and the network only, so a run
// resolves it once for all trials.
struct ResolvedPartition {
  std::vector<unsigned int> modules;
  DuplicateClusterIds duplicates; // over the rows that reach a leaf node
};

// Map the ids of the rows to leaf nodes, the last row winning for a repeated node; number the
// modules by ascending module id, counting only ids that got a node; and place the nodes no
// row reached. The rows of a multilayer partition need the state ids of the network.
ResolvedPartition resolvePartition(const PartitionSearch& search, const PartitionRows& partition, const ClusterMap::LayerNodeToStateId* layerNodeToStateId = nullptr);

/**
 * Make every leaf id of a tree the id of a state node. For higher-order networks, the row of a
 * physical node is expanded to its state nodes.
 * @param numNodesNotInNetwork set to the number of physical ids without a state node
 */
NodePaths normalizeTreePaths(const std::vector<InfoNode*>& leafNodes, const TreePaths& tree, unsigned int& numNodesNotInNetwork);

// The place of each leaf node in PartitionSearch::leafNodes(), by its state id
std::unordered_map<unsigned int, unsigned int> leafIndexByStateId(const PartitionSearch& search);

} // namespace infomap

#endif // PARTITION_INPUT_H_
