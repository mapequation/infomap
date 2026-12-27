/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapBase.h"
#include "InfoNode.h"
#include "../io/InfomapError.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../utils/formatters.h"

#include <stdexcept>
#include <string>
#include <vector>
#include <iomanip>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <cstring>

namespace infomap {

namespace {

  // A one-level tree path -- `2 0.15 "A" 1` -- names a top-level slot without saying
  // what sits in it, and its two readings are different partitions: "the root's second
  // child IS the leaf A", so A is in no module, or "module 2, with the child index left
  // off". Read it as the module.
  //
  // That is already what the rest of the reader does with the same spelling. A file
  // whose rows are ALL one level deep never reaches this ambiguity -- initTree's
  // `maxDepth == 2` shortcut routes it through initPartition, which gives every
  // top-level id a real module -- and neither does --two-level, which keeps path[0] as
  // the module id. Only a file that mixes a bare row with a deeper one took the other
  // reading, and it took it silently and inconsistently: whether it did depended on
  // which row sorted first, because haveModules() tests the root's first child alone
  //. The leaf-under-the-root shape it produced is also one the search never
  // builds and one Infomap will not accept a level down, where a parent holding a leaf
  // and a sub-module side by side is rejected outright.
  //
  // Only the DEPTH of the path matters here: initTree builds the module chain from
  // path[0..n-2] and never looks at the last index, so appending 1 says "in module k"
  // and nothing more. Two bare rows sharing a top-level id therefore land in the same
  // module, which is what the file says they do.
  void completeTopLevelLeafPaths(NodePaths& tree)
  {
    for (auto& nodePath : tree) {
      if (nodePath.second.size() == 1)
        nodePath.second.push_back(1);
    }
  }

} // namespace

InfomapBase& InfomapBase::initPartition(const std::string& clusterDataFile, bool hard, const Network* network)
{
  ClusterMap clusterMap;
  // Same test as readClusterData() in the run path.
  if (network != nullptr && network->isMultilayerNetwork() && m_config.isMultilayerNetwork()) {
    const auto& map = network->layerNodeToStateId();
    clusterMap.readClusterData(clusterDataFile, &map);
  } else {
    clusterMap.readClusterData(clusterDataFile);
  }
  return initPartition(clusterMap, hard);
}

InfomapBase& InfomapBase::initPartition(const ClusterMap& clusterMap, bool hard, const std::vector<unsigned int>* resolvedModules)
{
  Console().status("Initial", fmt::format(FMT_STRING("reading {}"), clusterMap.filename()));
  Console::detail(1, "init partition from file '{}'", clusterMap.filename());

  const auto& ext = clusterMap.extension();

  if (ext == "tree" || ext == "ftree") {
    unsigned int numTreeNodesNotInNetwork = 0;
    const auto normalizedTree = normalizeTreePaths(clusterMap.treePaths(), numTreeNodesNotInNetwork);
    if (numTreeNodesNotInNetwork > 0) {
      Console::note(1, "{} physical nodes in tree not found in network.", numTreeNodesNotInNetwork);
    }
    // --two-level keeps only the top-level module, so a ragged tree is fine there.
    if (!m_config.twoLevel)
      validateClusterDataTreeShape(normalizedTree);
    initTreeInput(normalizedTree, hard);
  } else if (ext == "clu") {
    // Repeated ids in this file are reported once per run by
    // RunSession::reportDuplicateIds, not here: this runs per trial, and per
    // trial it printed the warning ten times on -N10 and not at all under
    // --parallel-trials, where the worker's initTrialPartition is wrapped in
    // Log::ScopedMute.
    if (resolvedModules != nullptr)
      initPartition(*resolvedModules, hard);
    else
      initPartition(clusterMap.partition(), hard);
  }

  // An initial partition read from a .tree file is exactly the ragged case, so this has
  // to count over every branch, not only the first-child branch.
  const unsigned int initialDepth = numLevels();
  Console().status("Initial", fmt::format(FMT_STRING("generated {} levels, codelength {}"), initialDepth, io::toPrecision(m_hierarchicalCodelength)));
  Console::detail(1, "generated {} levels, codelength {:g} + {:g} = {}", initialDepth, getIndexCodelength(), m_hierarchicalCodelength - getIndexCodelength(), io::toPrecision(m_hierarchicalCodelength));

  return *this;
}

namespace {

  // Whether two leaves with these paths are children of the same module
  bool haveSameParent(const Path& a, const Path& b)
  {
    return a.size() == b.size() && !a.empty() && std::equal(a.begin(), a.end() - 1, b.begin());
  }

} // namespace

NodePaths InfomapBase::normalizeTreePaths(const TreePaths& tree, unsigned int& numNodesNotInNetwork) const
{
  numNodesNotInNetwork = 0;
  NodePaths normalized;
  normalized.reserve(tree.size());

  // Fast path: every row is a state-level leaf — pass through.
  bool allState = std::all_of(tree.begin(), tree.end(), [](const auto& tp) { return tp.idType == TreeLeafIdType::state; });
  if (allState) {
    for (const auto& tp : tree)
      normalized.emplace_back(tp.nodeId, tp.path);
    completeTopLevelLeafPaths(normalized);
    return normalized;
  }

  // Build physical -> [state ids] index across the active leaf set.
  std::unordered_map<unsigned int, SlimVector<unsigned int>> physicalToStateIds;
  physicalToStateIds.reserve(m_leafNodes.size());
  for (const auto* leafNode : m_leafNodes) {
    physicalToStateIds[leafNode->physicalId].push_back(leafNode->stateId);
  }

  // Count how many tree rows reference each physical id; a physical id may
  // appear multiple times (one row per state) on higher-order outputs.
  std::unordered_map<unsigned int, unsigned int> physicalRowCount;
  physicalRowCount.reserve(m_leafNodes.size());
  for (const auto& tp : tree) {
    if (tp.idType == TreeLeafIdType::physical)
      ++physicalRowCount[tp.nodeId];
  }

  std::unordered_map<unsigned int, unsigned int> physicalRowsConsumed;
  physicalRowsConsumed.reserve(m_leafNodes.size());
  std::unordered_map<unsigned int, unsigned int> physicalStatesConsumed;
  physicalStatesConsumed.reserve(m_leafNodes.size());
  // Physical nodes whose states are spread over more than one module. A physical .tree
  // has one row per (module, physical node) and no state ids, so which state went to
  // which module simply is not in the file -- the pairing below is ascending state id
  // against file order, which is a guess.
  unsigned int numSplitPhysicalNodes = 0;

  for (const auto& tp : tree) {
    if (tp.idType == TreeLeafIdType::state) {
      normalized.emplace_back(tp.nodeId, tp.path);
      continue;
    }

    const auto it = physicalToStateIds.find(tp.nodeId);
    if (it == physicalToStateIds.end()) {
      ++numNodesNotInNetwork;
      continue;
    }

    auto& rowsConsumed = physicalRowsConsumed[tp.nodeId];
    auto& statesConsumed = physicalStatesConsumed[tp.nodeId];
    const auto totalRows = physicalRowCount[tp.nodeId];
    const auto remainingRows = totalRows - rowsConsumed;
    const auto remainingStates = it->second.size() - statesConsumed;

    if (remainingStates == 0) {
      ++numNodesNotInNetwork;
      ++rowsConsumed;
      continue;
    }

    if (rowsConsumed == 0 && totalRows > 1 && it->second.size() > 1)
      ++numSplitPhysicalNodes;

    // If this is the last row for this physical id, claim every remaining state.
    // Otherwise consume one state per row, preserving 1:1 alignment when the
    // original output wrote one row per state.
    const auto statesToAssign = (remainingRows <= 1) ? remainingStates : 1u;
    for (unsigned int i = 0; i < statesToAssign; ++i) {
      normalized.emplace_back(it->second[statesConsumed + i], tp.path);
    }
    statesConsumed += statesToAssign;
    ++rowsConsumed;
  }

  if (numSplitPhysicalNodes > 0) {
    Console::warn(0,
                  "{} {} states split across modules in this tree. A physical "
                  "tree cannot express which state belongs to which module, so the states were paired "
                  "with the rows in ascending state-id order and the partition read back is likely not "
                  "the one that was written. Use the states tree (_states.tree) for an exact round trip.",
                  numSplitPhysicalNodes,
                  numSplitPhysicalNodes == 1 ? "physical node has its" : "physical nodes have their");
  }

  completeTopLevelLeafPaths(normalized);
  return normalized;
}

// Refuse cluster data that gives a module both a leaf and a sub-module as children.
//
// Called where a tree is *parsed from input*, not from initTree itself. initTree also
// materializes trees the engine generated -- the best-result restore, the deep-repair
// reseed, and on the columnar engine every trial's own partition -- which cannot mix
// depths by construction. Running the check there cost O(leaves x depth) std::map
// insertions per call to reject a condition that can never hold: ~1.6M insertions per
// trial on a 325k-node network. Validating where input enters keeps initTree a pure
// materialization step, and keeps ExitCode::InputError on a path that is actually
// handling input.
void InfomapBase::validateClusterDataTreeShape(const NodePaths& tree)
{
  // Refuse a module that would get both a leaf and a sub-module as children. The
  // search never produces that shape -- checked across 205k leaves at depths 2 to 8 --
  // and the code downstream assumes it cannot happen: the Newick writer emits an empty taxon for
  // the leaf, and the objective gives the same partition two different codelengths
  // depending on the order the rows appear in the file. Supporting the shape means
  // deciding what the map equation is for a module that codes a leaf and a sub-module
  // side by side, which is a modelling question rather than a fix, so the input is
  // named and rejected instead of silently reinterpreted. Callers skip the check
  // under --two-level, where initTree keeps only the top-level module of each path
  // and drops the sub-module structure anyway.
  std::map<Path, bool> prefixHasLeafChild;
  std::map<Path, bool> prefixHasModuleChild;
  const Path* previousPath = nullptr;
  for (const auto& nodePath : tree) {
    const auto& path = nodePath.second;
    if (path.size() < 2)
      continue;
    if (previousPath != nullptr && haveSameParent(path, *previousPath))
      continue;
    previousPath = &path;
    Path prefix;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
      prefix.push_back(path[i]);
      if (i + 2 == path.size())
        prefixHasLeafChild[prefix] = true;
      else
        prefixHasModuleChild[prefix] = true;
    }
  }
  for (const auto& it : prefixHasLeafChild) {
    if (prefixHasModuleChild.count(it.first) == 0)
      continue;
    std::string modulePath;
    for (const auto level : it.first) {
      if (!modulePath.empty())
        modulePath += ':';
      modulePath += io::stringify(level);
    }
    throw InfomapError(ExitCode::InputError,
                       fmt::format(FMT_STRING("Cluster data mixes depths under module {}: it has both a leaf node and a "
                                              "sub-module as children. Infomap's own output never has that shape, and the "
                                              "codelength of such a module is not defined, so the tree cannot be used as an "
                                              "initial partition. Give every node under module {} the same depth, or pass "
                                              "--two-level to keep only the top-level assignment."),
                                   modulePath,
                                   modulePath));
  }
}

// A hard partition keeps each of its modules whole, which a tree only defines for
// one level of modules. A deeper tree is refused rather than read as one of its
// levels. A one-level tree is the partition a .clu file gives, and is applied the
// same way; initTree has no hard partition and ran it as a soft one.
InfomapBase& InfomapBase::initTreeInput(const NodePaths& tree, bool hard)
{
  if (!hard)
    return initTree(tree);
  PartitionRows topModules;
  topModules.nodeIds.reserve(tree.size());
  topModules.moduleIds.reserve(tree.size());
  for (const auto& nodePath : tree) {
    const auto& path = nodePath.second;
    if (path.empty())
      continue;
    if (path.size() > 2)
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("A hard partition from a tree must be one level deep, but node {} is "
                                                "in a sub-module. Give only the top-level modules, as a .clu file does."),
                                     nodePath.first));
    topModules.nodeIds.push_back(nodePath.first);
    topModules.moduleIds.push_back(path[0]);
  }
  return initPartition(topModules, true);
}

InfomapBase& InfomapBase::initTree(const NodePaths& tree)
{
  Log(4) << "Init tree... ";
  int maxDepth = 2;
  // If only two-level partition, we can directly use initPartition
  for (const auto& nodePath : tree) {
    if (nodePath.second.size() > 2) {
      maxDepth = std::max(maxDepth, static_cast<int>(nodePath.second.size()));
    }
  }
  // A deeper tree under --two-level takes the same route, keeping each leaf's top-level
  // module and dropping the sub-module structure below it. That is the collapse the
  // hierarchical path performs with removeSubModules, and doing it here means the
  // objective is initialised by the branch that works: building the full tree and then
  // running a two-level search over it left the search with the deeper tree's
  // index/module codelengths, which it reported as 0 -- or, with the tuning loop
  // enabled, aborted on "fineTune() called but numLevels != 2".
  if (maxDepth == 2 || m_config.twoLevel) {
    PartitionRows topModules;
    topModules.nodeIds.reserve(tree.size());
    topModules.moduleIds.reserve(tree.size());
    for (const auto& nodePath : tree) {
      topModules.nodeIds.push_back(nodePath.first);
      topModules.moduleIds.push_back(nodePath.second[0]); // First level module
    }
    initPartition(topModules, false);
    // Score the tree for the side effect only. initPartition updates the objective's
    // aggregate bookkeeping but writes no InfoNode::codelength, so without this the
    // shortcut leaves every module holding whatever it held before -- 0 on a fresh
    // instance, or a stale value from an earlier, deeper trial on a reused one. The
    // deep branch below already ends in this same call, and the fields it writes are
    // read by the per-level table and by "codelength" per module in the JSON output.
    // restoreBestResult re-materializes a best-of-N winner through here and rewrites
    // the output file, so without this a flat winner puts zeros in the rewritten JSON.
    // The return value is deliberately dropped: initPartition has just set
    // m_hierarchicalCodelength from getCodelength(), which is what restoreBestResult
    // reports, and for the biased objective the sum over nodes need not agree with the
    // search bookkeeping to the last digit. Side effect only means no reported number
    // moves -- verified bit-identical over the benchmark set.
    //
    // It does cost one extra pass on --no-infomap with cluster data, where executeTrial
    // scores the tree again: web-NotreDame with a flat 325k-leaf tree goes 1.45-1.46s ->
    // 1.47-1.49s, +1.4%, while the same run with a deep tree is unchanged because the
    // branch below has always ended in this call. Every other caller either runs a search
    // that dwarfs the pass or scores once, and the alternative -- threading an "already
    // scored" flag from here into the trial loop -- buys back one pass on a path that
    // runs no search, at the price of a stateful contract between the two.
    calcCodelengthOnTree(root(), true);
    return *this;
  }

  // Tear down the existing partition. Detach the leaves first so that the
  // module destruction below does not also destroy them, then collect every
  // released leaf for re-attachment.
  std::unordered_map<unsigned int, unsigned int> nodeIdToIndex;
  nodeIdToIndex.reserve(m_leafNodes.size());
  unsigned int leafIndex = 0;
  for (auto* leafNode : m_leafNodes) {
    if (leafNode->parent != nullptr)
      leafNode->parent->releaseChildren();
    leafNode->parent = nullptr;
    leafNode->next = nullptr;
    leafNode->previous = nullptr;
    nodeIdToIndex[leafNode->stateId] = leafIndex;
    ++leafIndex;
  }
  m_root.deleteChildren();

  // Build the module tree by walking each path top-down and creating only
  // missing prefixes — this guarantees that two leaves sharing a path prefix
  // share the same ancestor modules, which is what determines codelength.
  std::map<Path, InfoNode*> moduleByPathPrefix;
  const Path* previousPath = nullptr;
  InfoNode* previousParent = nullptr;

  auto numNodesFound = 0;
  auto numNodesNotInNetwork = 0;
  for (const auto& nodePath : tree) {
    const auto& path = nodePath.second;
    if (path.empty())
      continue;

    ++numNodesFound;
    InfoNode* leafNode = nullptr;
    const auto nodeIdIt = nodeIdToIndex.find(nodePath.first);
    if (nodeIdIt == nodeIdToIndex.end()) {
      ++numNodesNotInNetwork;
      continue;
    }
    leafNode = m_leafNodes[nodeIdIt->second];

    // Most rows are in the same module as the row before
    if (previousPath != nullptr && haveSameParent(path, *previousPath)) {
      previousParent->addChild(leafNode);
      continue;
    }

    InfoNode* parent = &m_root;
    Path prefix;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
      prefix.push_back(path[i]);
      auto inserted = moduleByPathPrefix.emplace(prefix, nullptr);
      if (inserted.second) {
        auto* module = &allocNode();
        parent->addChild(module);
        inserted.first->second = module;
      }
      parent = inserted.first->second;
    }

    parent->addChild(leafNode);
    previousPath = &path;
    previousParent = parent;
    if (static_cast<int>(path.size()) > maxDepth)
      maxDepth = static_cast<int>(path.size());
  }

  if (numNodesNotInNetwork > 0) {
    Console::note(1, "{}/{} nodes in tree not found in network.", numNodesNotInNetwork, numNodesFound);
  }

  auto numNodesAddedToNeighbouringModules = 0;
  auto numNodesWithoutClusterInfo = 0;

  // Set orphaned nodes to their own or neighbouring module
  EdgeScratch orphanEdgeScratch;
  for (auto& leafNode : m_leafNodes) {
    if (leafNode->parent != nullptr) {
      continue;
    }

    ++numNodesWithoutClusterInfo;
    if (m_config.assignToNeighbouringModule) {
      // Take first neighbour that has a module assigned
      for (auto& edge : outEdges(*leafNode, orphanEdgeScratch)) {
        if (edge.neighbour->parent != nullptr) {
          edge.neighbour->parent->addChild(leafNode);
          ++numNodesAddedToNeighbouringModules;
          break;
        }
      }
      // Check incoming links if still orphan
      if (leafNode->parent == nullptr) {
        for (auto& edge : inEdges(*leafNode, orphanEdgeScratch)) {
          if (edge.neighbour->parent != nullptr) {
            edge.neighbour->parent->addChild(leafNode);
            ++numNodesAddedToNeighbouringModules;
            break;
          }
        }
      }
      // Set to own module if no neighbour module available
      if (leafNode->parent == nullptr) {
        auto* module = &allocNode();
        root().addChild(module);
        module->addChild(leafNode);
      }
    } else {
      // Set to own module if no neighbour module available
      auto* module = &allocNode();
      root().addChild(module);
      module->addChild(leafNode);
    }
  }
  if (numNodesWithoutClusterInfo > 0) {
    if (m_config.assignToNeighbouringModule) {
      Console::note(1, "{} nodes not found in tree, {} are put into neighbouring modules and {} into separate modules.", numNodesWithoutClusterInfo, numNodesAddedToNeighbouringModules, numNodesWithoutClusterInfo - numNodesAddedToNeighbouringModules);
    } else {
      Console::note(1, "{} nodes not found in tree are put into separate modules.", numNodesWithoutClusterInfo);
    }
  }

  aggregateFlowValuesFromLeafToRoot();
  initTree();
  initNetwork();
  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
  // Init partition to calculate indexCodelength and moduleCodelength
  if (haveModules())
    setActiveNetworkFromChildrenOfRoot();
  else
    setActiveNetworkFromLeafs();
  initPartition();

  m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  Console().status("Initial", fmt::format(FMT_STRING("codelength {:g}, {} levels, {} top modules"), m_hierarchicalCodelength, maxDepth, numTopModules()));
  Log(1) << std::setprecision(6);
  return *this;
}

/**
 * clusterIds is a map from nodeId -> clusterId
 */
InfomapBase& InfomapBase::setInitialPartitionRows(const std::vector<unsigned int>& layerIds,
                                                  const std::vector<unsigned int>& nodeIds,
                                                  const std::vector<unsigned int>& moduleIds)
{
  if (nodeIds.size() != moduleIds.size())
    throw std::invalid_argument("setInitialPartition: node/module arrays must have equal length");
  m_initialPartition.layerIds = layerIds;
  m_initialPartition.nodeIds = nodeIds;
  m_initialPartition.moduleIds = moduleIds;
  return *this;
}

InfomapBase& InfomapBase::initPartition(const PartitionRows& partition, bool hard)
{
  return initPartition(resolvePartition(partition, m_network).modules, hard);
}

InfomapBase::ResolvedPartition InfomapBase::resolvePartition(const PartitionRows& partition, const Network& network) const
{
  const unsigned int numNodes = numLeafNodes();

  // Leaf index by state id, hashed: one O(1) lookup per row and per link below.
  std::unordered_map<unsigned int, unsigned int> leafIndex;
  leafIndex.reserve(numNodes);
  for (unsigned int i = 0; i < numNodes; ++i)
    leafIndex.emplace(m_leafNodes[i]->stateId, i);

  // Each leaf's module id from its last row, and how many rows reached it.
  std::vector<unsigned int> moduleIdOfLeaf(numNodes, 0);
  std::vector<unsigned int> rowsOfLeaf(numNodes, 0);
  // Rows that changed a leaf's module, allocated on the first repeat: a
  // well-formed partition has one row per node and never needs it.
  std::vector<unsigned int> conflictingRowsOfLeaf;
  unsigned int numClusterNodeIdsNotInNetwork = 0;

  const auto* layerNodeToStateId = partition.hasLayers() ? &network.layerNodeToStateId() : nullptr;

  for (std::size_t row = 0; row < partition.size(); ++row) {
    auto stateId = partition.nodeIds[row];
    if (layerNodeToStateId != nullptr) {
      const auto layerId = partition.layerIds[row];
      const auto nodeId = partition.nodeIds[row];
      const auto notInNetwork = [&]() {
        return std::out_of_range("Initial partition references a multilayer node not in the network: (layer " + std::to_string(layerId) + ", node " + std::to_string(nodeId) + ")");
      };
      const auto layerIt = layerNodeToStateId->find(layerId);
      if (layerIt == layerNodeToStateId->end())
        throw notInNetwork();
      const auto nodeIt = layerIt->second.find(nodeId);
      if (nodeIt == layerIt->second.end())
        throw notInNetwork();
      stateId = nodeIt->second;
    }
    const auto leafIt = leafIndex.find(stateId);
    if (leafIt == leafIndex.end()) {
      ++numClusterNodeIdsNotInNetwork;
      continue;
    }
    const auto leaf = leafIt->second;
    const auto moduleId = partition.moduleIds[row];
    if (rowsOfLeaf[leaf] != 0 && moduleIdOfLeaf[leaf] != moduleId) {
      if (conflictingRowsOfLeaf.empty())
        conflictingRowsOfLeaf.assign(numNodes, 0);
      ++conflictingRowsOfLeaf[leaf];
    }
    moduleIdOfLeaf[leaf] = moduleId; // the last row wins
    ++rowsOfLeaf[leaf];
  }

  if (numClusterNodeIdsNotInNetwork > 0) {
    Console::note(1, "{} node ids in cluster file not found in network.", numClusterNodeIdsNotInNetwork);
  }

  ResolvedPartition resolved;

  // Repeats, over the rows that reached a leaf. The example id is there to
  // illustrate the problem, so a conflicting id always beats one that merely
  // repeats a row verbatim; within a tier the id with the most rows wins, and
  // then the smallest id.
  auto& duplicates = resolved.duplicates;
  bool exampleIsConflicting = false;
  for (unsigned int leaf = 0; leaf < numNodes; ++leaf) {
    const auto rows = rowsOfLeaf[leaf];
    if (rows < 2)
      continue;
    const auto conflicting = conflictingRowsOfLeaf.empty() ? 0u : conflictingRowsOfLeaf[leaf];
    const auto nodeId = m_leafNodes[leaf]->stateId;
    duplicates.rows += rows - 1;
    ++duplicates.ids;
    const bool isConflicting = conflicting > 0;
    if (isConflicting) {
      duplicates.conflictingRows += conflicting;
      ++duplicates.conflictingIds;
    }
    const bool betterTier = isConflicting && !exampleIsConflicting;
    const bool sameTier = isConflicting == exampleIsConflicting;
    const bool moreRows = sameTier && rows > duplicates.maxRowsForOneId;
    const bool smallerIdOnTie = sameTier && rows == duplicates.maxRowsForOneId && nodeId < duplicates.exampleId;
    if (betterTier || moreRows || smallerIdOnTie) {
      duplicates.maxRowsForOneId = rows;
      duplicates.exampleId = nodeId;
      exampleIsConflicting = isConflicting;
    }
  }

  // Number the modules by ascending module id, counting only the ids that got a
  // node, so ids the network does not have leave no empty module behind.
  std::vector<unsigned int> usedModuleIds;
  usedModuleIds.reserve(numNodes);
  for (unsigned int leaf = 0; leaf < numNodes; ++leaf) {
    if (rowsOfLeaf[leaf] != 0)
      usedModuleIds.push_back(moduleIdOfLeaf[leaf]);
  }
  std::sort(usedModuleIds.begin(), usedModuleIds.end());
  usedModuleIds.erase(std::unique(usedModuleIds.begin(), usedModuleIds.end()), usedModuleIds.end());

  auto& modules = resolved.modules;
  modules.assign(numNodes, 0);
  unsigned int numNodesWithoutClusterInfo = 0;
  for (unsigned int leaf = 0; leaf < numNodes; ++leaf) {
    if (rowsOfLeaf[leaf] == 0) {
      ++numNodesWithoutClusterInfo;
      continue;
    }
    modules[leaf] = static_cast<unsigned int>(std::lower_bound(usedModuleIds.begin(), usedModuleIds.end(), moduleIdOfLeaf[leaf]) - usedModuleIds.begin());
  }

  if (numNodesWithoutClusterInfo == 0) {
    return resolved;
  }

  auto moduleIndex = static_cast<unsigned int>(usedModuleIds.size());
  // Reused as the placed flag: a leaf a row reached, or one placed below.
  auto& placed = rowsOfLeaf;

  if (m_config.assignToNeighbouringModule) {
    Console::note(1, "{} nodes not found in cluster file are put into neighbouring modules if possible.", numNodesWithoutClusterInfo);
    EdgeScratch edgeScratch;
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (placed[i] != 0)
        continue;
      // Check out edges greedily for connected modules
      auto& node = *m_leafNodes[i];
      for (auto& e : outEdges(node, edgeScratch)) {
        const auto targetNodeIndex = leafIndex.find(e.neighbour->stateId)->second;
        if (placed[targetNodeIndex] != 0) {
          placed[i] = 1;
          modules[i] = modules[targetNodeIndex];
          break;
        }
      }
      if (placed[i] == 0) {
        // Check in edges greedily for connected modules
        for (auto& e : inEdges(node, edgeScratch)) {
          const auto sourceNodeIndex = leafIndex.find(e.neighbour->stateId)->second;
          if (placed[sourceNodeIndex] != 0) {
            placed[i] = 1;
            modules[i] = modules[sourceNodeIndex];
            break;
          }
        }
      }
      if (placed[i] == 0) {
        // No connected node with a module index, fall back to create new module
        placed[i] = 1;
        modules[i] = moduleIndex;
        ++moduleIndex;
      }
    }
  } else {
    Console::note(1, "{} nodes not found in cluster file are put into separate modules.", numNodesWithoutClusterInfo);
    // Put non-selected nodes in its own module
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (placed[i] == 0) {
        modules[i] = moduleIndex;
        ++moduleIndex;
      }
    }
  }

  return resolved;
}

InfomapBase& InfomapBase::initPartition(std::vector<std::vector<unsigned int>>& clusters, bool hard)
{
  Log(3).print("\n -> Init {} partition... ", hard ? "hard" : "soft") << std::flush;
  unsigned int numNodes = numLeafNodes();
  // Get module indices from the merge structure
  std::vector<unsigned int> modules(numNodes);
  std::vector<unsigned int> selectedNodes(numNodes, 0);
  unsigned int moduleIndex = 0;

  for (auto& cluster : clusters) {
    if (cluster.empty())
      continue;
    for (auto id : cluster) {
      ++selectedNodes[id];
      modules[id] = moduleIndex;
    }
    ++moduleIndex;
  }

  // Put non-selected nodes in its own module
  unsigned int numNodesWithoutClusterInfo = 0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (selectedNodes[i] == 0) {
      modules[i] = moduleIndex;
      ++moduleIndex;
      ++numNodesWithoutClusterInfo;
    }
  }
  if (numNodesWithoutClusterInfo > 0)
    Console::note(1, "{} nodes not found in cluster file are put into separate modules.", numNodesWithoutClusterInfo);

  return initPartition(modules, hard);
}

InfomapBase& InfomapBase::initPartition(const std::vector<unsigned int>& modules, bool hard)
{
  removeModules();
  setActiveNetworkFromLeafs();
  // Re-init the objective for the leaf network before scoring a leaf partition on it.
  // The objective's network-level terms (the base map equation's nodeFlow_log_nodeFlow,
  // and each derived objective's equivalent) describe whichever network was active when
  // they were last initialised -- root's children, not necessarily the leaves. Both the
  // multi-level branch of initTree and the fast super-level search leave them initialised
  // for a *module* network. Restore them here: a two-level partition on a reused instance
  // would otherwise score the leaves against the module network's terms, and its codelength
  // could come out one whole one-level codelength too low, even negative.
  // removeModules() above has just made the leaves root's children again, which is what
  // initNetwork() reads. Skip it when the terms already describe the leaf network: the
  // walk is over every leaf through the sibling chain, and paying it per trial costs
  // web-NotreDame --two-level --columnar ~2.5% for nothing.
  restoreLeafNetworkTerms();
  initPartitionFrom(modules);
  consolidateModules(false);

  if (hard) {
    // Save the original network
    m_originalLeafNodes.swap(m_leafNodes);

    // Use the pre-partitioned network as the new leaf network
    unsigned int numNodesInNewNetwork = numTopModules();
    m_leafNodes.resize(numNodesInNewNetwork);
    unsigned int nodeIndex = 0;
    unsigned int numLinksInNewNetwork = 0;
    for (InfoNode& node : m_root) {
      m_leafNodes[nodeIndex] = &node;
      // Give the hard module a node id of its own, so that a tree saved by node id over this
      // network (the super-level tree in hierarchicalPartition) can be rebuilt with initTree.
      node.stateId = nodeIndex;
      // Collapse children
      node.collapseChildren();
      numLinksInNewNetwork += node.outDegree();
      ++nodeIndex;
    }

    Console::detail(1, "hard-partitioned the network to {} nodes and {} links with codelength {}", numNodesInNewNetwork, numLinksInNewNetwork, io::stringify(*this));
  } else {
    Console().status("Initial", fmt::format(FMT_STRING("codelength {}, {} top modules"), io::stringify(*this), numTopModules()));
  }
  m_hierarchicalCodelength = getCodelength();

  return *this;
}

} // namespace infomap
