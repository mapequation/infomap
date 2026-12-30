/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModuleTree.h"
#include "../utils/HugePages.h"

#include <algorithm>
#include <limits>
#include <numeric>

namespace infomap {

unsigned int ModuleTree::maxDepth() const
{
  unsigned int maxDepth = 0;
  const auto modules = m_root.modules();
  for (auto it = modules.begin(); it != modules.end(); ++it)
    maxDepth = std::max(maxDepth, it.depth() + 1); // The children of a leaf module are one below it
  return maxDepth;
}

namespace {

  bool hasModuleChild(const InfoNode& node)
  {
    return std::any_of(node.begin(), node.end(), [](const InfoNode& child) { return !child.isLeaf(); });
  }

} // namespace

void LeafStore::reset(std::size_t capacity)
{
  clear();
  m_storage.reset(new unsigned char[capacity * sizeof(InfoNode)]);
  m_capacity = capacity;
  adviseHugePages(m_storage.get(), capacity * sizeof(InfoNode));
}

void LeafStore::clear() noexcept
{
  for (std::size_t i = 0; i < m_size; ++i)
    begin()[i].~InfoNode();
  m_storage.reset();
  m_capacity = 0;
  m_size = 0;
}

unsigned int ModuleTree::removeModules()
{
  const unsigned int numLevels = maxDepth() - 1;
  if (numLevels == 0)
    return 0;
  // In the order of the tree, as sums over the nodes round differently in another
  std::vector<InfoNode*> nodes;
  nodes.reserve(m_leafNodes.size());
  for (ModuleNode& module : m_root.modules()) {
    if (module.isLeafModule())
      for (InfoNode& node : module)
        nodes.push_back(&node);
  }
  m_root.removeModulesOf(nodes);
  return numLevels;
}

unsigned int ModuleTree::removeSubModules() noexcept
{
  // Until no top module has a module child, as the branches of the tree can differ in depth
  unsigned int numLevels = 0;
  while (std::any_of(m_root.begin(), m_root.end(), hasModuleChild)) {
    for (ModuleNode& module : m_root.childModules())
      module.replaceChildrenWithGrandChildren();
    ++numLevels;
  }
  return numLevels;
}

void ModuleTree::clear() noexcept
{
  m_root.deleteChildren();
  m_root.physicalNodes().clear();
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  m_root.objectiveData.clear();
#endif
  m_leafNodes.clear();
  m_collapsedLeafNodes.clear();
  m_leafStore.clear();
  m_leafIds = std::make_shared<const LeafIds>();
  m_subModules.clear();
  m_leafTeleportFlow.reset();
  m_leafExtras.clear();
  m_leafPhysicalNodes.clear();
  m_leafEdges.reset();
  m_virtualLeafEdges.reset();
  m_leafLevelEdges.reset();
}

bool ModuleTree::gatherTopModules()
{
  constexpr std::size_t minFreeNodes = 10000;
  if (m_modulePool.freeCount() < std::max<std::size_t>(minFreeNodes, numLeafNodes() / 8) || !haveModules())
    return false;
  std::vector<ModuleNode*> modules;
  modules.reserve(numTopModules());
  for (ModuleNode& module : m_root.childModules())
    modules.push_back(&module);
  m_modulePool.startChunk(modules.size());
  std::vector<ModulePtr> oldModules;
  oldModules.reserve(modules.size());
  for (auto& module : modules) {
    ModuleNode& old = *module;
    ModulePtr newModule = own(m_modulePool.allocInNewChunk());
    module = newModule.get();
    oldModules.push_back(old.moveTo(std::move(newModule)));
  }
  oldModules.clear();
  m_modulePool.releaseEmptyChunks();
  return true;
}

void ModuleTree::reserveLeafNodes(std::size_t numNodes)
{
  if (numLeafNodes() != 0)
    throw std::logic_error("ModuleTree::reserveLeafNodes() called on a tree that has leaf nodes");
  // The freed slots of an earlier tree would spread the modules over its memory
  if (m_modulePool.freeCount() != 0)
    m_modulePool.releaseEmptyChunks();
  m_leafStore.reset(numNodes);
  m_leafNodes.reserve(numNodes);
}

void ModuleTree::collapseTopModules()
{
  m_collapsedLeafNodes.swap(m_leafNodes);
  m_leafNodes.clear();
  m_subModules.clear();
  m_leafPhysicalNodes.clear();
  m_leafNodes.reserve(numTopModules());
  m_collapsedIds.reset(numTopModules());
  for (ModuleNode& module : m_root.childModules()) {
    module.collapseChildren();
    m_collapsedIds.add(numLeafNodes(), 0, 0); // To find it by
    m_leafNodes.push_back(&module);
  }
  numberNodes(m_leafNodes);
}

void ModuleTree::numberNodes(const std::vector<InfoNode*>& nodes)
{
  const auto numNodes = static_cast<unsigned int>(nodes.size());
  unsigned int maxNumber = 0;
  bool areNumbered = true;
  for (unsigned int i = 0; i < numNodes; ++i) {
    areNumbered = areNumbered && nodes[i]->number == i;
    maxNumber = std::max(maxNumber, nodes[i]->number);
  }
  if (areNumbered)
    return;

  // Only nodes with edges are asked for. The others need not have numbers of their own.
  constexpr auto none = std::numeric_limits<unsigned int>::max();
  std::vector<unsigned int> newNumber(std::size_t { maxNumber } + 1, none);
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (nodes[i]->degree() == 0)
      continue;
    if (newNumber[nodes[i]->number] != none)
      throw std::logic_error("ModuleTree::numberNodes(): two nodes with edges have the same number");
    newNumber[nodes[i]->number] = i;
  }
  const auto follow = [&](Range<InfoEdge*> edges) {
    for (InfoEdge& edge : edges) {
      if (edge.neighbour > maxNumber || newNumber[edge.neighbour] == none)
        throw std::logic_error("ModuleTree::numberNodes(): an edge leads out of the network");
      edge.neighbour = newNumber[edge.neighbour];
    }
  };
  for (unsigned int i = 0; i < numNodes; ++i) {
    follow(nodes[i]->ownOutEdges());
    follow(nodes[i]->ownInEdges());
    nodes[i]->number = i;
  }
}

unsigned int ModuleTree::expandCollapsedModules()
{
  unsigned int numNodes = 0;
  for (InfoNode* node : m_leafNodes) {
    ModuleNode* const module = &node->asModule();
    numNodes += module->expandChildren();
    // Under the root it stays, as replaced by its nodes there, the partition it was part of
    // would be lost
    if (!module->parent()->isRoot())
      module->replaceWithChildren();
  }
  m_collapsedLeafNodes.swap(m_leafNodes);
  m_subModules.clear();
  m_leafPhysicalNodes.clear();
  return numNodes;
}

InfoEdge* ModuleTree::reserveLeafEdges(const std::vector<unsigned int>& outDegree, const std::vector<unsigned int>& inDegree)
{
  // Each edge is stored at both of its ends
  const auto numOutEdges = std::accumulate(outDegree.begin(), outDegree.end(), std::size_t { 0 });
  const auto numEdges = std::accumulate(inDegree.begin(), inDegree.end(), numOutEdges);
  m_leafEdges.reset(new InfoEdge[numEdges], std::default_delete<InfoEdge[]>());
  InfoEdge* next = m_leafEdges.get();
  for (std::size_t i = 0; i < m_leafNodes.size(); ++i)
    next = m_leafNodes[i]->useEdgeBlock(next, outDegree[i], inDegree[i]);
  return m_leafEdges.get();
}

void ModuleTree::shareLeafEdges(const ModuleTree& other)
{
  if (!other.storesLeafEdges() || other.numLeafNodes() != numLeafNodes())
    throw std::logic_error("ModuleTree::shareLeafEdges(): the other tree has other leaf nodes or no edges");
  m_leafEdges = other.m_leafEdges;
  for (std::size_t i = 0; i < m_leafNodes.size(); ++i)
    m_leafNodes[i]->shareEdgesOf(*other.m_leafNodes[i]);
}

void ModuleTree::useVirtualLeafEdges(std::shared_ptr<const VirtualLeafEdges::ImplicitLinks> links, double flowScale)
{
  m_virtualLeafEdges = std::make_unique<const VirtualLeafEdges>(std::move(links), m_leafNodes, flowScale);
}

void ModuleTree::useLeafLevelEdges(std::shared_ptr<const ColumnarLevel> level)
{
  m_leafLevelEdges = std::make_unique<const LeafLevelEdges>(std::move(level), m_leafNodes);
}

} // namespace infomap
