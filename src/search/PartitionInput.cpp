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
#include "../utils/formatters.h"

#include <algorithm>
#include <limits>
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

  void placeNodesWithoutModule(const PartitionSearch& search, std::vector<unsigned int>& modules, unsigned int numModules, const std::unordered_map<unsigned int, unsigned int>& leafIndex)
  {
    const Config& config = search.getConfig();
    const auto numWithoutModule = std::count(modules.begin(), modules.end(), noModule);
    if (numWithoutModule == 0)
      return;
    if (config.assignToNeighbouringModule)
      Console::note(1, "{} nodes not found in cluster file are put into neighbouring modules if possible.", numWithoutModule);
    else
      Console::note(1, "{} nodes not found in cluster file are put into separate modules.", numWithoutModule);

    const auto moduleOf = [&](const InfoNode& leafNode) { return modules[leafIndex.find(leafNode.stateId)->second]; };
    for (unsigned int i = 0; i < search.numLeafNodes(); ++i) {
      if (modules[i] != noModule)
        continue;
      if (config.assignToNeighbouringModule) {
        const InfoNode* neighbour = search.findNeighbour(*search.leafNodes()[i], [&](const InfoNode& node) { return moduleOf(node) != noModule; });
        if (neighbour != nullptr)
          modules[i] = moduleOf(*neighbour);
      }
      if (modules[i] == noModule)
        modules[i] = numModules++;
    }
  }
} // namespace

std::unordered_map<unsigned int, unsigned int> leafIndexByStateId(const PartitionSearch& search)
{
  std::unordered_map<unsigned int, unsigned int> leafIndex;
  leafIndex.reserve(search.numLeafNodes());
  for (unsigned int i = 0; i < search.numLeafNodes(); ++i)
    leafIndex.emplace(search.leafNodes()[i]->stateId, i);
  return leafIndex;
}

ResolvedPartition resolvePartition(const PartitionSearch& search, const PartitionRows& partition, const ClusterMap::LayerNodeToStateId* layerNodeToStateId)
{
  const auto leafIndex = leafIndexByStateId(search);
  RowsOfLeaves rows(search.numLeafNodes());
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
  resolved.duplicates = countDuplicates(rows, search.leafNodes());
  resolved.modules.assign(search.numLeafNodes(), noModule);
  const unsigned int numModules = numberModules(rows, resolved.modules);
  placeNodesWithoutModule(search, resolved.modules, numModules, leafIndex);
  return resolved;
}

void PartitionSearch::initPartition(const ClusterMap& clusterMap, const std::vector<unsigned int>& resolvedModules, bool hard)
{
  Console().status("Initial", fmt::format(FMT_STRING("reading {}"), clusterMap.filename()));
  Console::detail(1, "init partition from file '{}'", clusterMap.filename());

  if (clusterMap.extension() == "clu")
    initPartition(resolvedModules, hard);
  else
    initTreeInput(clusterMap.treePaths(), hard, "physical nodes in tree");

  const unsigned int numLevels = maxTreeDepth();
  Console().status("Initial", fmt::format(FMT_STRING("generated {} levels, codelength {}"), numLevels, io::toPrecision(m_hierarchicalCodelength)));
  Console::detail(1, "generated {} levels, codelength {:g} + {:g} = {}", numLevels, getIndexCodelength(), m_hierarchicalCodelength - getIndexCodelength(), io::toPrecision(m_hierarchicalCodelength));
}

void PartitionSearch::initPartition(const std::vector<unsigned int>& modules, bool hard)
{
  removeModules();
  setActiveNetworkFromLeafs();
  // A search or a deeper tree before this can have left the objective with the terms of a network
  // of modules
  restoreLeafNetworkTerms();
  initPartitionFrom(modules);
  consolidateModules(false);

  if (hard)
    useModulesAsLeafNodes();
  else
    Console().status("Initial", fmt::format(FMT_STRING("codelength {}, {} top modules"), io::stringify(objective()), numTopModules()));
  m_hierarchicalCodelength = getCodelength();
}

void PartitionSearch::useModulesAsLeafNodes()
{
  m_originalLeafNodes.swap(m_leafNodes);
  m_leafNodes.clear();
  m_leafNodes.reserve(numTopModules());
  unsigned int numLinks = 0;
  for (InfoNode& module : m_root) {
    // An id of its own, by which initTree() finds it
    module.stateId = static_cast<unsigned int>(m_leafNodes.size());
    module.collapseChildren();
    numLinks += module.outDegree();
    m_leafNodes.push_back(&module);
  }
  Console::detail(1, "hard-partitioned the network to {} nodes and {} links with codelength {}", numLeafNodes(), numLinks, io::stringify(objective()));
}

void PartitionSearch::restoreHardPartition()
{
  unsigned int numNodes = 0;
  for (InfoNode* module : m_leafNodes) {
    numNodes += module->expandChildren();
    // A hard module directly under the root, as every one is under --no-infomap, stays a
    // module. Replaced by its nodes there, the partition it was part of would be lost.
    if (!module->parent()->isRoot())
      module->replaceWithChildren();
  }
  Console::detail(1, "expanded {} hard modules to {} original nodes", numLeafNodes(), numNodes);
  m_originalLeafNodes.swap(m_leafNodes);
}

} // namespace infomap
