/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionInput.h"
#include "PartitionSearch.h"
#include "../core/InfoNode.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace infomap {

namespace {
  constexpr unsigned int noModule = std::numeric_limits<unsigned int>::max();

  // The rows of a partition, gathered for each leaf node
  struct RowsOfLeaves {
    explicit RowsOfLeaves(unsigned int numLeaves) : moduleId(numLeaves, 0), numRows(numLeaves, 0) {}

    // The last row for a leaf node wins
    void add(unsigned int leaf, unsigned int rowModuleId)
    {
      if (numRows[leaf] != 0 && moduleId[leaf] != rowModuleId) {
        if (numConflicts.empty())
          numConflicts.assign(numRows.size(), 0);
        ++numConflicts[leaf];
      }
      moduleId[leaf] = rowModuleId;
      ++numRows[leaf];
    }

    std::vector<unsigned int> moduleId;
    std::vector<unsigned int> numRows;
    // Rows that changed the module of a leaf node. Empty until there is one, as most partitions
    // have one row for each node.
    std::vector<unsigned int> numConflicts;
  };

  unsigned int stateIdOfRow(const PartitionRows& partition, std::size_t row, const ClusterMap::LayerNodeToStateId* layerNodeToStateId)
  {
    const auto nodeId = partition.nodeIds[row];
    if (!partition.hasLayers())
      return nodeId;
    const auto layerId = partition.layerIds[row];
    const auto layer = layerNodeToStateId->find(layerId);
    if (layer != layerNodeToStateId->end()) {
      const auto node = layer->second.find(nodeId);
      if (node != layer->second.end())
        return node->second;
    }
    throw std::out_of_range("Initial partition references a multilayer node not in the network: (layer " + std::to_string(layerId) + ", node " + std::to_string(nodeId) + ")");
  }

  // The example to show the user is a node whose rows disagree, if there is one. Among those, or
  // else among all with more than one row, it is the one with most rows and then the smallest id.
  DuplicateClusterIds countDuplicates(const RowsOfLeaves& rows, const std::vector<InfoNode*>& leafNodes)
  {
    DuplicateClusterIds duplicates;
    for (std::size_t leaf = 0; leaf < leafNodes.size(); ++leaf) {
      const auto numRows = rows.numRows[leaf];
      if (numRows < 2)
        continue;
      const auto numConflicts = rows.numConflicts.empty() ? 0u : rows.numConflicts[leaf];
      const bool isFirstConflict = numConflicts > 0 && duplicates.conflictingIds == 0;
      const bool isOutranked = numConflicts == 0 && duplicates.conflictingIds > 0;
      duplicates.rows += numRows - 1;
      ++duplicates.ids;
      if (numConflicts > 0) {
        duplicates.conflictingRows += numConflicts;
        ++duplicates.conflictingIds;
      }

      const auto nodeId = leafNodes[leaf]->stateId;
      const bool isWorse = numRows > duplicates.maxRowsForOneId || (numRows == duplicates.maxRowsForOneId && nodeId < duplicates.exampleId);
      if (isFirstConflict || (!isOutranked && isWorse)) {
        duplicates.maxRowsForOneId = numRows;
        duplicates.exampleId = nodeId;
      }
    }
    return duplicates;
  }

  // Number the modules by ascending id, and only those with a node, so that no module is empty.
  // Returns the number of modules.
  unsigned int numberModules(const RowsOfLeaves& rows, std::vector<unsigned int>& modules)
  {
    std::vector<unsigned int> usedIds;
    usedIds.reserve(modules.size());
    for (std::size_t leaf = 0; leaf < modules.size(); ++leaf) {
      if (rows.numRows[leaf] != 0)
        usedIds.push_back(rows.moduleId[leaf]);
    }
    std::sort(usedIds.begin(), usedIds.end());
    usedIds.erase(std::unique(usedIds.begin(), usedIds.end()), usedIds.end());

    for (std::size_t leaf = 0; leaf < modules.size(); ++leaf) {
      if (rows.numRows[leaf] != 0)
        modules[leaf] = static_cast<unsigned int>(std::lower_bound(usedIds.begin(), usedIds.end(), rows.moduleId[leaf]) - usedIds.begin());
    }
    return static_cast<unsigned int>(usedIds.size());
  }

  void placeNodesWithoutModule(const PartitionTree& tree, std::vector<unsigned int>& modules, unsigned int numModules, const std::unordered_map<unsigned int, unsigned int>& leafIndex)
  {
    const Config& config = tree.config();
    const auto numWithoutModule = std::count(modules.begin(), modules.end(), noModule);
    if (numWithoutModule == 0)
      return;
    if (config.assignToNeighbouringModule)
      Console::note(1, "{} nodes not found in cluster file are put into neighbouring modules if possible.", numWithoutModule);
    else
      Console::note(1, "{} nodes not found in cluster file are put into separate modules.", numWithoutModule);

    const auto moduleOf = [&](const InfoNode& leafNode) { return modules[leafIndex.find(leafNode.stateId)->second]; };
    for (unsigned int i = 0; i < tree.numLeafNodes(); ++i) {
      if (modules[i] != noModule)
        continue;
      if (config.assignToNeighbouringModule) {
        const InfoNode* neighbour = tree.findNeighbour(*tree.leafNodes()[i], [&](const InfoNode& node) { return moduleOf(node) != noModule; });
        if (neighbour != nullptr)
          modules[i] = moduleOf(*neighbour);
      }
      if (modules[i] == noModule)
        modules[i] = numModules++;
    }
  }
} // namespace

std::unordered_map<unsigned int, unsigned int> leafIndexByStateId(const PartitionTree& tree)
{
  std::unordered_map<unsigned int, unsigned int> leafIndex;
  leafIndex.reserve(tree.numLeafNodes());
  for (unsigned int i = 0; i < tree.numLeafNodes(); ++i)
    leafIndex.emplace(tree.leafNodes()[i]->stateId, i);
  return leafIndex;
}

ResolvedPartition resolvePartition(const PartitionTree& tree, const PartitionRows& partition, const ClusterMap::LayerNodeToStateId* layerNodeToStateId)
{
  const auto leafIndex = leafIndexByStateId(tree);
  RowsOfLeaves rows(tree.numLeafNodes());
  unsigned int numNotInNetwork = 0;
  for (std::size_t row = 0; row < partition.size(); ++row) {
    const auto leaf = leafIndex.find(stateIdOfRow(partition, row, layerNodeToStateId));
    if (leaf == leafIndex.end())
      ++numNotInNetwork;
    else
      rows.add(leaf->second, partition.moduleIds[row]);
  }
  if (numNotInNetwork > 0)
    Console::note(1, "{} node ids in cluster file not found in network.", numNotInNetwork);

  ResolvedPartition resolved;
  resolved.duplicates = countDuplicates(rows, tree.leafNodes());
  resolved.modules.assign(tree.numLeafNodes(), noModule);
  const unsigned int numModules = numberModules(rows, resolved.modules);
  placeNodesWithoutModule(tree, resolved.modules, numModules, leafIndex);
  return resolved;
}

void PartitionSearch::initPartition(const ClusterMap& clusterMap, const std::vector<unsigned int>& resolvedModules, bool hard)
{
  Console().status("Initial", fmt::format(FMT_STRING("reading {}"), clusterMap.filename()));
  Console::detail(1, "init partition from file '{}'", clusterMap.filename());

  if (clusterMap.format() == ClusterMap::Format::Clu)
    initPartition(resolvedModules, hard);
  else
    initTreeInput(clusterMap.treePaths(), hard, "physical nodes in tree");

  const unsigned int numLevels = m_tree.maxTreeDepth();
  const double codelength = m_tree.getHierarchicalCodelength();
  Console().status("Initial", fmt::format(FMT_STRING("generated {} levels, codelength {}"), numLevels, text::toPrecision(codelength)));
  Console::detail(1, "generated {} levels, codelength {:g} + {:g} = {}", numLevels, getIndexCodelength(), codelength - getIndexCodelength(), text::toPrecision(codelength));
}

void PartitionSearch::initPartition(const std::vector<unsigned int>& modules, bool hard)
{
  // A search or a deeper tree before this can have left the objective with the terms of a network
  // of modules
  reset();
  setActiveNetworkFromLeafs();
  initPartitionFrom(modules);
  consolidateModules(false);

  if (hard)
    m_tree.useModulesAsLeafNodes();
  else
    Console().status("Initial", fmt::format(FMT_STRING("codelength {}, {} top modules"), text::stringify(m_tree.objective()), m_tree.numTopModules()));
  m_tree.setHierarchicalCodelength(getCodelength());
}

} // namespace infomap
