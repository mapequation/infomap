/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModuleTree.h"
#include "columnar/ColumnarLevel.h"
#include "../utils/Range.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>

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

unsigned int ModuleTree::removeModules()
{
  const unsigned int numLevels = maxDepth() - 1;
  if (numLevels == 0)
    return 0;
  // In the order of the tree, as sums over the nodes round differently in another
  std::vector<InfoNode*> nodes;
  nodes.reserve(m_leafNodes.size());
  for (InfoNode& module : m_root.modules()) {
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
    for (InfoNode& module : m_root)
      module.replaceChildrenWithGrandChildren();
    ++numLevels;
  }
  return numLevels;
}

void ModuleTree::clear() noexcept
{
  m_root.deleteChildren(); // but not the leaf nodes, which are not theirs
  for (InfoNode* node : m_leafNodesAreModules ? m_collapsedLeafNodes : m_leafNodes)
    m_nodePool.free(node);
  m_root.clearPhysicalNodes();
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  m_root.objectiveData.clear();
#endif
  m_leafNodes.clear();
  m_collapsedLeafNodes.clear();
  m_leafNodesAreModules = false;
  m_leafData = {};
  m_leafEdges.reset();
  m_virtualLeafEdges.reset();
  m_leafLevelEdges.reset();
}

bool ModuleTree::gatherTopModules()
{
  constexpr std::size_t minFreeNodes = 10000;
  if (m_nodePool.freeCount() < std::max<std::size_t>(minFreeNodes, numLeafNodes() / 8) || !haveModules())
    return false;
  std::vector<InfoNode*> modules;
  modules.reserve(numTopModules());
  for (InfoNode& module : m_root)
    modules.push_back(&module);
  m_nodePool.startChunk(modules.size());
  std::vector<NodePtr> oldModules;
  oldModules.reserve(modules.size());
  for (auto& module : modules) {
    InfoNode& old = *module;
    auto part = std::make_unique<ModulePart>();
    part->pool = &m_nodePool;
    NodePtr newModule(m_nodePool.allocInNewChunk());
    newModule->makeModule(std::move(part));
    module = newModule.get();
    oldModules.push_back(old.moveTo(std::move(newModule)));
  }
  oldModules.clear();
  m_nodePool.releaseEmptyChunks();
  return true;
}

void ModuleTree::reserveLeafNodes(std::size_t numNodes)
{
  if (numLeafNodes() != 0)
    throw std::logic_error("ModuleTree::reserveLeafNodes() called on a tree that has leaf nodes");
  // The freed slots of an earlier tree would spread the nodes over its memory
  if (m_nodePool.freeCount() != 0)
    m_nodePool.releaseEmptyChunks();
  // To the exact number, as a recursive search keeps many small trees at once
  if (numNodes != 0)
    m_nodePool.startChunk(numNodes);
  m_leafNodes.reserve(numNodes);
}

void ModuleTree::collapseTopModules()
{
  std::vector<InfoNode*> modules;
  modules.reserve(numTopModules());
  m_collapsedIds.reset(numTopModules());
  for (InfoNode& module : m_root) {
    module.collapseChildren();
    m_collapsedIds.add(static_cast<unsigned int>(modules.size()), 0, 0); // To find it by
    modules.push_back(&module);
  }
  numberNodes(modules);
  m_collapsedLeafNodes = std::move(m_leafNodes);
  m_leafNodes = std::move(modules);
  m_leafNodesAreModules = true;
}

void ModuleTree::addTeleportParts(const InfoNode& node, MemoryTeleportation::Parts& parts) const
{
  // In a search for modules of modules, the leaf nodes have the parts of a module too
  const MemoryTeleportation::Parts& ofModule = extras(node).teleportParts;
  if (node.isModule() || !ofModule.empty())
    parts.insert(parts.end(), ofModule.begin(), ofModule.end());
  else
    m_leafData.memoryTeleportation()->addParts(m_leafData.stateOf(node.number), parts);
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

ModuleTree::LentModuleEdges::LentModuleEdges(ModuleTree& tree) : m_tree(tree)
{
  std::vector<InfoNode*> modules;
  modules.reserve(tree.numTopModules());
  unsigned int numNumbers = 0;
  for (InfoNode& module : tree.root()) {
    if (module.degree() == 0)
      continue;
    modules.push_back(&module);
    numNumbers = std::max(numNumbers, module.number + 1);
  }
  m_nextInEdge.resize(numNumbers);
  m_modulesByIndex = modules;
  std::sort(m_modulesByIndex.begin(), m_modulesByIndex.end(), [](const InfoNode* a, const InfoNode* b) { return a->index < b->index; });
#if INFOMAP_CHECK_INVARIANTS
  std::vector<unsigned int> indices(numNumbers);
  for (const InfoNode* module : modules)
    indices[module->number] = module->index;
  for (InfoNode* module : modules) {
    const EdgeRange edges = module->inEdges();
    if (!std::is_sorted(edges.begin(), edges.end(), [&](const InfoEdge& a, const InfoEdge& b) { return indices[a.neighbour] < indices[b.neighbour]; }))
      throw std::logic_error("LentModuleEdges: the modules no longer have the indices that their in-edges are in the order of");
  }
#endif
  writeInEdges(modules);
  tree.m_lendsModuleEdges = true;
}

ModuleTree::LentModuleEdges::~LentModuleEdges()
{
  m_tree.m_lendsModuleEdges = false;
  writeInEdges(m_modulesByIndex);
}

void ModuleTree::LentModuleEdges::writeInEdges(const std::vector<InfoNode*>& modules)
{
  for (InfoNode* module : modules)
    m_nextInEdge[module->number] = module->ownInEdges().begin();
  for (InfoNode* module : modules) {
    for (const InfoEdge& edge : module->outEdges())
      *m_nextInEdge[edge.neighbour]++ = { module->number, edge.flow() };
  }
}

unsigned int ModuleTree::expandCollapsedModules()
{
  unsigned int numNodes = 0;
  for (InfoNode* module : m_leafNodes) {
    numNodes += module->expandChildren();
    // Under the root it stays, as replaced by its nodes there, the partition it was part of
    // would be lost
    if (!module->parent()->isRoot())
      module->replaceWithChildren();
  }
  m_collapsedLeafNodes.swap(m_leafNodes);
  m_leafNodesAreModules = false;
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

void ModuleTree::useVirtualLeafEdges(std::shared_ptr<const VirtualLeafEdges::ImplicitLinks> links, std::shared_ptr<const VirtualLeafEdges::ImplicitLinks::FlowScales> flow, double flowScale)
{
  if (links->numNodes() != numLeafNodes())
    throw std::logic_error("ModuleTree::useVirtualLeafEdges(): the links are not those of the leaf nodes");
  m_virtualLeafEdges = std::make_unique<const VirtualLeafEdges>(std::move(links), std::move(flow), flowScale);
}

void ModuleTree::useLeafLevelEdges(std::shared_ptr<const ColumnarLevel> level)
{
  if (static_cast<std::size_t>(level->n) != m_leafNodes.size())
    throw std::logic_error("ModuleTree::useLeafLevelEdges(): the units of the level are not the leaf nodes");
  m_leafLevelEdges = std::make_unique<const LeafLevelEdges>(std::move(level));
}

} // namespace infomap
