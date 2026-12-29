/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionInput.h"
#include "PartitionSearch.h"
#include "TreeFlow.h"
#include "../core/ColumnarStack.h"
#include "../core/InfoNode.h"
#include "../utils/InfomapError.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <map>
#include <unordered_map>
#include <vector>

namespace infomap {

namespace {
  // A path with only one index says which module the node is in, and not where it is among the
  // nodes of that module. That place is never read, so any will do.
  void completePathsOfOneIndex(NodePaths& tree)
  {
    for (auto& nodePath : tree) {
      if (nodePath.second.size() == 1)
        nodePath.second.push_back(1);
    }
  }

  // Whether two leaf nodes with these paths are children of the same module
  bool haveSameParent(const Path& a, const Path& b)
  {
    return a.size() == b.size() && !a.empty() && std::equal(a.begin(), a.end() - 1, b.begin());
  }

  // The map equation has no codelength for a module of both nodes and modules, and the search
  // never makes one
  void refuseModulesOfNodesAndModules(const NodePaths& tree)
  {
    std::map<Path, bool> hasLeafChild;
    std::map<Path, bool> hasModuleChild;
    const Path* previousPath = nullptr;
    for (const auto& nodePath : tree) {
      const auto& path = nodePath.second;
      if (path.size() < 2)
        continue;
      if (previousPath != nullptr && haveSameParent(path, *previousPath))
        continue;
      previousPath = &path;
      Path module(path.begin(), path.end() - 1);
      hasLeafChild[module] = true;
      for (module.pop_back(); !module.empty(); module.pop_back())
        hasModuleChild[module] = true;
    }

    for (const auto& it : hasLeafChild) {
      if (hasModuleChild.count(it.first) == 0)
        continue;
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("Cluster data mixes depths under module {0}: it has both a leaf node and a "
                                                "sub-module as children. Infomap's own output never has that shape, and the "
                                                "codelength of such a module is not defined, so the tree cannot be used as an "
                                                "initial partition. Give every node under module {0} the same depth, or pass "
                                                "--two-level to keep only the top-level assignment."),
                                     text::stringify(it.first, ":")));
    }
  }

  // A node can only be in one place of a tree. The reader of .tree files refuses a repeated state
  // id, but JSON input can give a state a path twice, or both the state and its node one.
  void refuseRepeatedNodes(const NodePaths& tree)
  {
    std::vector<unsigned int> nodeIds;
    nodeIds.reserve(tree.size());
    for (const auto& nodePath : tree)
      nodeIds.push_back(nodePath.first);
    std::sort(nodeIds.begin(), nodeIds.end());
    const auto repeated = std::adjacent_find(nodeIds.begin(), nodeIds.end());
    if (repeated != nodeIds.end())
      throw InfomapError(ExitCode::InputError, fmt::format(FMT_STRING("State id {} has more than one path in the initial partition. Give each state one path, either its own or that of its node."), *repeated));
  }

  PartitionRows topModulesOf(const NodePaths& tree)
  {
    PartitionRows topModules;
    topModules.nodeIds.reserve(tree.size());
    topModules.moduleIds.reserve(tree.size());
    for (const auto& nodePath : tree) {
      if (nodePath.second.empty())
        continue;
      topModules.nodeIds.push_back(nodePath.first);
      topModules.moduleIds.push_back(nodePath.second[0]);
    }
    return topModules;
  }

  using LeafIndex = std::unordered_map<unsigned int, unsigned int>; // By state id

  // The depth of the tree that the nodes of the network make. A row for another node places
  // nothing, so a tree that is only deeper there is one of two levels.
  std::size_t maxDepthOf(const NodePaths& tree, const LeafIndex& leafIndex)
  {
    std::size_t maxDepth = 2;
    for (const auto& nodePath : tree) {
      if (nodePath.second.size() > maxDepth && leafIndex.count(nodePath.first) != 0)
        maxDepth = nodePath.second.size();
    }
    return maxDepth;
  }

  // The state nodes of a physical node, and the rows of a tree that are for it
  struct PhysicalNode {
    std::vector<unsigned int> stateIds;
    unsigned int numRows = 0;
    unsigned int numRowsRead = 0;
    unsigned int numStatesPlaced = 0;
  };

  std::vector<NodePtr> takeLeafNodes(const std::vector<InfoNode*>& leafNodes)
  {
    auto nodes = InfoNode::takeFromParents(leafNodes);
    for (NodePtr& node : nodes)
      node->forgetPlace();
    return nodes;
  }

  void placeLeafNodesByPath(PartitionTree& tree, std::vector<NodePtr>& leafNodes, const NodePaths& paths, const LeafIndex& leafIndex)
  {
    std::map<Path, InfoNode*> modules; // By their path
    const Path* previousPath = nullptr;
    InfoNode* parent = nullptr;
    unsigned int numNodes = 0;
    unsigned int numNotInNetwork = 0;
    for (const auto& nodePath : paths) {
      const auto& path = nodePath.second;
      if (path.empty())
        continue;
      ++numNodes;
      const auto leaf = leafIndex.find(nodePath.first);
      if (leaf == leafIndex.end()) {
        ++numNotInNetwork;
        continue;
      }

      // Most rows are in the same module as the row before
      if (previousPath == nullptr || !haveSameParent(path, *previousPath)) {
        parent = &tree.root();
        Path modulePath;
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
          modulePath.push_back(path[i]);
          InfoNode*& module = modules[modulePath];
          if (module == nullptr)
            module = &parent->addChild(tree.moduleTree().makeNode());
          parent = module;
        }
        previousPath = &path;
      }
      parent->addChild(std::move(leafNodes[leaf->second]));
    }
    if (numNotInNetwork > 0)
      Console::note(1, "{}/{} nodes in tree not found in network.", numNotInNetwork, numNodes);
  }

  /**
   * Place the leaf nodes in the modules of all levels, from the lowest.
   * @param numModules on each level
   * @param moduleOf (level, unit) the module that a unit of the level below is in
   * @param isLeftOut (level, module) whether the module above has what this one has in its place
   */
  template <typename ModuleOf, typename IsLeftOut>
  void placeLeafNodesByLevel(PartitionTree& tree, std::vector<NodePtr>& leafNodes, const std::vector<std::size_t>& numModules, ModuleOf moduleOf, IsLeftOut isLeftOut)
  {
    const std::size_t numLevels = numModules.size();
    std::vector<IdVector<InfoNode*>> nodes(numLevels);
    for (std::size_t level = 0; level < numLevels; ++level)
      nodes[level].assign(numModules[level], nullptr);
    std::vector<int> modules(numLevels);

    for (std::size_t leaf = 0; leaf < leafNodes.size(); ++leaf) {
      InfoNode*& lowest = nodes[0][moduleOf(0, static_cast<int>(leaf))];
      if (lowest == nullptr) {
        int unit = static_cast<int>(leaf);
        for (std::size_t level = 0; level < numLevels; ++level)
          modules[level] = unit = moduleOf(level, unit);
        InfoNode* parent = &tree.root();
        for (std::size_t level = numLevels; level-- > 0;) {
          InfoNode*& module = nodes[level][modules[level]];
          if (module == nullptr)
            module = isLeftOut(level, modules[level]) ? parent : &parent->addChild(tree.moduleTree().makeNode());
          parent = module;
        }
      }
      lowest->addChild(std::move(leafNodes[leaf]));
    }
  }

  void placeLeafNodesByStack(PartitionTree& tree, std::vector<NodePtr>& leafNodes, const ColumnarStack& stack)
  {
    std::vector<std::size_t> numModules;
    for (int level = 1; level <= stack.topLevel(); ++level)
      numModules.push_back(static_cast<std::size_t>(stack.size(level)));
    placeLeafNodesByLevel(tree, leafNodes, numModules, [&](std::size_t level, int unit) { return stack.parent(static_cast<int>(level), unit); }, [](std::size_t, int) { return false; });
  }

  void placeLeafNodesByModules(PartitionTree& tree, std::vector<NodePtr>& leafNodes, const std::vector<IdVector<int>>& moduleOf)
  {
    std::vector<std::size_t> numModules;
    std::vector<IdVector<int>> numUnits; // In each module
    for (std::size_t level = 0; level < moduleOf.size(); ++level) {
      numModules.push_back(level + 1 < moduleOf.size() ? moduleOf[level + 1].size() : static_cast<std::size_t>(*std::max_element(moduleOf[level].begin(), moduleOf[level].end())) + 1);
      numUnits.emplace_back(numModules.back(), 0);
      for (const int module : moduleOf[level])
        ++numUnits.back()[module];
    }
    placeLeafNodesByLevel(tree, leafNodes, numModules, [&](std::size_t level, int unit) { return moduleOf[level][unit]; }, [&](std::size_t level, int module) { return level > 0 && numUnits[level][module] == 1; });
  }

  void placeLeafNodesWithoutPath(PartitionTree& tree, std::vector<NodePtr>& leafNodes)
  {
    const Config& config = tree.config();
    unsigned int numWithoutPath = 0;
    unsigned int numInNeighbouringModules = 0;
    for (NodePtr& leafNode : leafNodes) {
      if (leafNode == nullptr)
        continue;
      ++numWithoutPath;
      const InfoNode* neighbour = nullptr;
      if (config.assignToNeighbouringModule)
        neighbour = tree.findNeighbour(*leafNode, [](const InfoNode& node) { return node.parent() != nullptr; });
      if (neighbour != nullptr) {
        neighbour->parent()->addChild(std::move(leafNode));
        ++numInNeighbouringModules;
      } else {
        tree.root().addChild(tree.moduleTree().makeNode()).addChild(std::move(leafNode));
      }
    }
    if (numWithoutPath == 0)
      return;
    if (config.assignToNeighbouringModule)
      Console::note(1, "{} nodes not found in tree, {} are put into neighbouring modules and {} into separate modules.", numWithoutPath, numInNeighbouringModules, numWithoutPath - numInNeighbouringModules);
    else
      Console::note(1, "{} nodes not found in tree are put into separate modules.", numWithoutPath);
  }

  // The state nodes and the rows of each physical node, for the rows of the tree that are for one
  std::unordered_map<unsigned int, PhysicalNode> physicalNodesOfTree(const std::vector<InfoNode*>& leafNodes, const TreePaths& tree)
  {
    std::unordered_map<unsigned int, PhysicalNode> physicalNodes;
    const auto isPhysical = [](const TreePath& row) { return row.idType == TreeLeafIdType::physical; };
    if (std::none_of(tree.begin(), tree.end(), isPhysical))
      return physicalNodes;
    physicalNodes.reserve(leafNodes.size());
    for (const auto* leafNode : leafNodes)
      physicalNodes[leafNode->physicalId].stateIds.push_back(leafNode->stateId);
    for (const auto& row : tree) {
      const auto it = isPhysical(row) ? physicalNodes.find(row.nodeId) : physicalNodes.end();
      if (it != physicalNodes.end())
        ++it->second.numRows;
    }
    return physicalNodes;
  }

  void warnAboutSplitPhysicalNodes(unsigned int numSplit)
  {
    Console::warn(0,
                  "{} {} states split across modules in this tree. A physical "
                  "tree cannot express which state belongs to which module, so the states were paired "
                  "with the rows in ascending state-id order and the partition read back is likely not "
                  "the one that was written. Use the states tree (_states.tree) for an exact round trip.",
                  numSplit,
                  numSplit == 1 ? "physical node has its" : "physical nodes have their");
  }
} // namespace

NodePaths normalizeTreePaths(const std::vector<InfoNode*>& leafNodes, const TreePaths& tree, unsigned int& numNodesNotInNetwork)
{
  numNodesNotInNetwork = 0;
  NodePaths normalized;
  normalized.reserve(tree.size());

  auto physicalNodes = physicalNodesOfTree(leafNodes, tree);
  unsigned int numSplitPhysicalNodes = 0;
  for (const auto& row : tree) {
    if (row.idType == TreeLeafIdType::state) {
      normalized.emplace_back(row.nodeId, row.path);
      continue;
    }
    const auto it = physicalNodes.find(row.nodeId);
    if (it == physicalNodes.end() || it->second.numStatesPlaced == it->second.stateIds.size()) {
      ++numNodesNotInNetwork;
      continue;
    }

    // Each row places one state node, and the last row all that are left
    PhysicalNode& node = it->second;
    const auto numStates = static_cast<unsigned int>(node.stateIds.size());
    if (node.numRowsRead == 0 && node.numRows > 1 && numStates > 1)
      ++numSplitPhysicalNodes;
    ++node.numRowsRead;
    const unsigned int end = node.numRowsRead == node.numRows ? numStates : node.numStatesPlaced + 1;
    for (; node.numStatesPlaced < end; ++node.numStatesPlaced)
      normalized.emplace_back(node.stateIds[node.numStatesPlaced], row.path);
  }

  if (numSplitPhysicalNodes > 0)
    warnAboutSplitPhysicalNodes(numSplitPhysicalNodes);
  completePathsOfOneIndex(normalized);
  return normalized;
}

void PartitionSearch::initTreeInput(const TreePaths& paths, bool hard, const char* nodesName)
{
  unsigned int numNodesNotInNetwork = 0;
  const auto tree = normalizeTreePaths(m_tree.leafNodes(), paths, numNodesNotInNetwork);
  if (numNodesNotInNetwork > 0)
    Console::note(1, "{} {} not found in network.", numNodesNotInNetwork, nodesName);
  // --two-level only keeps the top modules, where any tree will do
  if (!m_config.twoLevel) {
    refuseModulesOfNodesAndModules(tree);
    if (std::any_of(tree.begin(), tree.end(), [](const NodePath& nodePath) { return nodePath.second.size() > 2; }))
      refuseRepeatedNodes(tree);
  }
  if (!hard) {
    initTree(tree);
    return;
  }

  // The modules to keep whole are only clear from a tree with one level of them
  for (const auto& nodePath : tree) {
    if (nodePath.second.size() > 2)
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("A hard partition from a tree must be one level deep, but node {} is "
                                                "in a sub-module. Give only the top-level modules, as a .clu file does."),
                                     nodePath.first));
  }
  initPartition(resolvePartition(m_tree, topModulesOf(tree)).modules, true);
}

void PartitionSearch::initTree(const NodePaths& tree)
{
  Log(4) << "Init tree... ";
  m_tree.useIndexCodelengthOfObjective();
  const auto leafIndex = leafIndexByStateId(m_tree);
  const auto maxDepth = maxDepthOf(tree, leafIndex);
  if (maxDepth == 2 || m_config.twoLevel) {
    initTreeOfTopModules(resolvePartition(m_tree, topModulesOf(tree)).modules);
    return;
  }

  auto nodes = takeLeafNodes(m_tree.leafNodes());
  m_tree.root().deleteChildren();
  placeLeafNodesByPath(m_tree, nodes, tree, leafIndex);
  placeLeafNodesWithoutPath(m_tree, nodes);
  scorePlacedTree(maxDepth);
}

void PartitionSearch::initTree(const ColumnarStack& stack)
{
  if (!stack.hasModules()) {
    initTree(NodePaths());
    return;
  }
  m_tree.useIndexCodelengthOfObjective();
  if (stack.topLevel() == 1 || m_config.twoLevel) {
    std::vector<unsigned int> modules(m_tree.numLeafNodes());
    for (std::size_t leaf = 0; leaf < modules.size(); ++leaf) {
      int unit = static_cast<int>(leaf);
      for (int level = 0; level < stack.topLevel(); ++level)
        unit = stack.parent(level, unit);
      modules[leaf] = static_cast<unsigned int>(unit);
    }
    initTreeOfTopModules(modules);
    return;
  }

  {
    auto nodes = takeLeafNodes(m_tree.leafNodes());
    m_tree.root().deleteChildren();
    placeLeafNodesByStack(m_tree, nodes, stack);
  }
  scorePlacedTree(static_cast<std::size_t>(stack.topLevel()) + 1);
}

void PartitionSearch::initTree(const std::vector<IdVector<int>>& moduleOf)
{
  m_tree.useIndexCodelengthOfObjective();
  if (moduleOf.size() == 1) {
    initTreeOfTopModules(std::vector<unsigned int>(moduleOf.front().begin(), moduleOf.front().end()));
    return;
  }

  {
    auto nodes = takeLeafNodes(m_tree.leafNodes());
    m_tree.root().deleteChildren();
    placeLeafNodesByModules(m_tree, nodes, moduleOf);
  }
  scorePlacedTree(moduleOf.size() + 1);
}

void PartitionSearch::initTreeOfTopModules(const std::vector<unsigned int>& modules)
{
  initPartition(modules);
  // For the codelength of each module. That of the tree is the one from initPartition().
  m_tree.calcCodelengthOnTree(m_tree.root(), true);
}

void PartitionSearch::scorePlacedTree(std::size_t maxDepth)
{
  aggregateFlow(m_tree);
  m_tree.objective().initTree(m_tree.root());
  m_tree.initObjectiveForNetwork();
  m_tree.updateNumNonTrivialTopModules();
  // For the index and module codelength of the top modules
  if (m_tree.haveModules())
    setActiveNetworkFromChildrenOfRoot();
  else
    setActiveNetworkFromLeafs();
  initActivePartition();

  m_tree.scoreTree();
  Console().status("Initial", fmt::format(FMT_STRING("codelength {:g}, {} levels, {} top modules"), m_tree.getHierarchicalCodelength(), maxDepth, m_tree.numTopModules()));
}

} // namespace infomap
