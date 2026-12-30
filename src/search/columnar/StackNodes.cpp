/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "StackNodes.h"
#include "LevelDissolution.h"
#include "../../core/ColumnarStack.h"
#include "../../core/InfoNode.h"

#include <algorithm>
#include <cstddef>
#include <unordered_map>
#include <utility>

namespace infomap {

namespace {

  // A path in a tree ends with the place of the leaf node in its module, which nothing here depends on
  constexpr unsigned int leafPlace = 1;

  bool isInModule(const InfoNode* node) { return node != nullptr && !node->isRoot(); }

  template <typename Function>
  NodePaths pathOfEach(const std::vector<InfoNode*>& leafNodes, Function modulesFromLowest)
  {
    NodePaths paths;
    paths.reserve(leafNodes.size());
    std::vector<unsigned int> modules;
    for (std::size_t leaf = 0; leaf < leafNodes.size(); ++leaf) {
      modules.assign(1, leafPlace);
      modulesFromLowest(static_cast<int>(leaf), modules);
      paths.emplace_back(leafNodes[leaf]->stateId, std::vector<unsigned int>(modules.rbegin(), modules.rend()));
    }
    return paths;
  }

} // namespace

ModulePaths modulePathsOf(const std::vector<InfoNode*>& leafNodes)
{
  ModulePaths paths;
  paths.reserve(leafNodes.size());
  std::unordered_map<const InfoNode*, int> idOf;
  std::vector<int> fromLowest;
  for (const InfoNode* leaf : leafNodes) {
    fromLowest.clear();
    for (const ModuleNode* module = leaf->parent(); isInModule(module); module = module->parent())
      fromLowest.push_back(idOf.emplace(module, static_cast<int>(idOf.size())).first->second);
    paths.emplace_back(fromLowest.rbegin(), fromLowest.rend());
  }
  return paths;
}

ModulePaths modulePathsOf(const NodePaths& tree, const std::vector<InfoNode*>& leafNodes)
{
  std::unordered_map<unsigned int, std::size_t> leafOfState;
  leafOfState.reserve(leafNodes.size());
  for (std::size_t leaf = 0; leaf < leafNodes.size(); ++leaf)
    leafOfState.emplace(leafNodes[leaf]->stateId, leaf);

  ModulePaths paths(leafNodes.size());
  for (const auto& node : tree) {
    const auto leaf = leafOfState.find(node.first);
    if (leaf == leafOfState.end() || node.second.size() < 2)
      return {};
    paths[leaf->second].assign(node.second.begin(), node.second.end() - 1);
  }
  const bool isAnyMissing = std::any_of(paths.begin(), paths.end(), [](const std::vector<int>& path) { return path.empty(); });
  return isAnyMissing ? ModulePaths() : paths;
}

NodePaths nodePathsOf(const ColumnarStack& stack, const std::vector<InfoNode*>& leafNodes)
{
  if (!stack.hasModules())
    return {};
  return pathOfEach(leafNodes, [&](int leaf, std::vector<unsigned int>& modules) {
    int unit = leaf;
    for (int level = 0; level < stack.topLevel(); ++level) {
      unit = stack.parent(level, unit);
      modules.push_back(static_cast<unsigned int>(unit) + 1);
    }
  });
}

NodePaths nodePathsOf(const ColumnarStack& stack, const LevelDissolution& dissolution, const std::vector<InfoNode*>& leafNodes)
{
  return pathOfEach(leafNodes, [&](int leaf, std::vector<unsigned int>& modules) {
    for (int node = dissolution.nodeOf(1, stack.leafModule(leaf)); node != 0; node = dissolution.parentOf(node))
      modules.push_back(static_cast<unsigned int>(node));
  });
}

std::vector<std::vector<ModuleNode*>> nodesOfStack(const ColumnarStack& stack, const std::vector<InfoNode*>& leafNodes, const std::vector<int>& numAdded)
{
  if (!stack.hasModules() || leafNodes.empty())
    return {};
  const int top = stack.topLevel();
  std::vector<std::vector<ModuleNode*>> nodes(static_cast<std::size_t>(top) + 1);
  for (int level = 1; level <= top; ++level)
    nodes[static_cast<std::size_t>(level)].assign(static_cast<std::size_t>(stack.size(level)), nullptr);

  for (std::size_t leaf = 0; leaf < leafNodes.size(); ++leaf) {
    ModuleNode* node = leafNodes[leaf]->parent();
    const bool isInRoot = !isInModule(node);
    // The modules that were added are right above the lowest one
    const int lastAdded = numAdded.empty() ? 0 : 1 + numAdded[leaf];
    int unit = static_cast<int>(leaf);
    for (int level = 1; level <= top; ++level) {
      unit = stack.parent(level - 1, unit);
      const bool isAdded = level <= lastAdded && (level > 1 || isInRoot);
      if (isAdded)
        continue;
      ModuleNode*& nodeOfModule = nodes[static_cast<std::size_t>(level)][static_cast<std::size_t>(unit)];
      if (!isInModule(node) || (nodeOfModule != nullptr && nodeOfModule != node))
        return {};
      nodeOfModule = node;
      node = node->parent();
    }
    if (isInModule(node))
      return {}; // The tree is deeper
  }
  return nodes;
}

} // namespace infomap
