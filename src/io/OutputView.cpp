/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputView.h"
#include "../core/InfomapBase.h"
#include "../core/InfoNode.h"
#include "../core/iterators/InfomapIterator.h"
#include "../network/StateNetwork.h"
#include "../utils/convert.h"

#include <algorithm>

namespace infomap {

OutputView::OutputView(InfomapBase& infomap, const StateNetwork& network, bool states)
    : m_infomap(infomap), m_network(network), m_states(states) {}

bool OutputView::isHigherOrderPhysicalLevel() const
{
  return m_infomap.getConfig().haveMemory() && !m_states;
}

bool OutputView::isMultilayer() const
{
  return m_infomap.getConfig().isMultilayerNetwork();
}

bool OutputView::hasMetaData() const
{
  return m_infomap.getConfig().haveMetaData();
}

const char* OutputView::nodeIdHeaderName() const
{
  return m_states ? "state_id" : "node_id";
}

unsigned int OutputView::leafId(const OutputLeafRow& row) const
{
  return m_states ? row.stateId : row.physicalId;
}

unsigned int OutputView::leafId(const OutputTreeRow& row) const
{
  return m_states ? row.stateId : row.physicalId;
}

void OutputView::forEachLeaf(int moduleIndexLevel, OutputLeafPolicy filter, const LeafCallback& callback)
{
  if (isHigherOrderPhysicalLevel()) {
    for (auto it(m_infomap.iterTreePhysical(moduleIndexLevel)); !it.isEnd(); ++it) {
      InfoNode& node = *it;
      if (node.isLeaf() && shouldIncludeLeaf(node, filter)) {
        callback(leafRow(node, it.path(), it.moduleId(), it.modularCentrality()));
      }
    }
    return;
  }

  for (auto it(m_infomap.iterTree(moduleIndexLevel)); !it.isEnd(); ++it) {
    InfoNode& node = *it;
    if (node.isLeaf() && shouldIncludeLeaf(node, filter)) {
      callback(leafRow(node, it.path(), it.moduleId(), it.modularCentrality()));
    }
  }
}

std::vector<unsigned int> OutputView::multilevelModules(unsigned int numModuleLevels, OutputLeafPolicy filter)
{
  std::vector<unsigned int> modules(static_cast<std::size_t>(numModuleLevels) * m_infomap.numLeafNodes());
  for (unsigned int level = 1; level <= numModuleLevels; ++level) {
    std::size_t i = level - 1;
    for (auto it(m_infomap.iterTree(static_cast<int>(level))); !it.isEnd(); ++it) {
      if (it->isLeaf() && shouldIncludeLeaf(*it, filter)) {
        modules[i] = it.moduleId();
        i += numModuleLevels;
      }
    }
  }
  return modules;
}

void OutputView::forEachTreeNode(const TreeCallback& callback)
{
  if (isHigherOrderPhysicalLevel()) {
    for (auto it(m_infomap.iterTreePhysical()); !it.isEnd(); ++it) {
      callback(treeRow(*it, it.depth()));
    }
    return;
  }

  for (auto it(m_infomap.iterTree()); !it.isEnd(); ++it) {
    callback(treeRow(*it, it.depth()));
  }
}

void OutputView::forEachModule(const ModuleCallback& callback)
{
  auto linksByModulePath = moduleLinks();
  const OutputModuleLinkFlows emptyLinks;
  for (auto it(m_infomap.iterModules()); !it.isEnd(); ++it) {
    const auto path = io::stringify(it.path(), ":");
    const auto& module = *it;
    const auto linksIt = linksByModulePath.find(path);
    const auto& links = linksIt == linksByModulePath.end() ? emptyLinks : linksIt->second;
    callback({
        io::stringify(it.path(), ","),
        path.empty() ? "root" : path,
        module.data.enterFlow,
        module.data.exitFlow,
        module.childDegree(),
        module.codelength,
        links,
    });
  }
}

std::unordered_map<unsigned int, OutputStateNodeTarget> OutputView::stateNodeTargets()
{
  std::unordered_map<unsigned int, OutputStateNodeTarget> targets;
  targets.reserve(m_infomap.leafNodes().size());

  if (isHigherOrderPhysicalLevel()) {
    for (auto it(m_infomap.iterTreePhysical()); !it.isEnd(); ++it) {
      if (it->isLeaf()) {
        for (auto stateId : it->stateNodes()) {
          targets[stateId] = { it->parent, it.childIndex() };
        }
      }
    }
    return targets;
  }

  for (auto it(m_infomap.iterTree()); !it.isEnd(); ++it) {
    if (it->isLeaf()) {
      targets[it->stateId] = { it->parent, it.childIndex() };
    }
  }

  return targets;
}

namespace {

  // Where a module sits in the tree. Reading its index or depth off the tree walks
  // the siblings at every level, which is too slow to do for each link.
  struct ModulePosition {
    const ModulePosition* parent = nullptr; // null for the root
    const InfoNode* module = nullptr;
    unsigned int childIndex = 0;
    unsigned int depth = 0;
    mutable OutputModuleLinkFlows* links = nullptr; // set by the first link within the module
  };

  class ModulePositions {
  public:
    const ModulePosition& at(InfoNode* module)
    {
      const auto known = m_positions.find(module);
      if (known != m_positions.end())
        return known->second;

      auto parentIt = InfomapParentIterator(module);
      ++parentIt;
      if (parentIt.isEnd()) {
        auto& root = m_positions[module];
        root.module = module;
        return root;
      }

      // Number all the siblings in one walk.
      const auto& parent = at(parentIt.current());
      const InfoNode* sibling = module;
      while (sibling->previous != nullptr)
        sibling = sibling->previous;
      for (unsigned int index = 0; sibling != nullptr; sibling = sibling->next, ++index) {
        auto& position = m_positions[sibling];
        position.parent = &parent;
        position.module = sibling;
        position.childIndex = index;
        position.depth = parent.depth + 1;
      }
      return m_positions.at(module);
    }

  private:
    std::unordered_map<const InfoNode*, ModulePosition> m_positions;
  };

  struct LeafPosition {
    const ModulePosition* parent = nullptr;
    unsigned int childIndex = 0;
  };

  // The position of each leaf by its state id, looked up for both ends of each link: in an
  // array when the ids leave few gaps, as they mostly do, and otherwise in a hash table.
  class LeafPositions {
  public:
    LeafPositions(const std::unordered_map<unsigned int, OutputStateNodeTarget>& targets, ModulePositions& modules)
    {
      std::size_t numIds = 0;
      for (const auto& target : targets)
        numIds = std::max(numIds, static_cast<std::size_t>(target.first) + 1);
      m_isDense = numIds <= 4 * targets.size();
      if (m_isDense)
        m_byId.resize(numIds);
      else
        m_sparse.reserve(targets.size());
      for (const auto& target : targets) {
        const LeafPosition position { &modules.at(target.second.parent), target.second.childIndex };
        if (m_isDense)
          m_byId[target.first] = position;
        else
          m_sparse.emplace(target.first, position);
      }
    }

    const LeafPosition& at(unsigned int stateId) const { return m_isDense ? m_byId[stateId] : m_sparse.at(stateId); }

  private:
    bool m_isDense = false;
    std::vector<LeafPosition> m_byId;
    std::unordered_map<unsigned int, LeafPosition> m_sparse;
  };

  // The path from the root, read off the numbered positions. InfoNode::calculatePath()
  // walks the siblings, which is quadratic when done for each of many top modules.
  std::vector<unsigned int> modulePath(const ModulePosition& position)
  {
    std::vector<unsigned int> path;
    for (const auto* current = &position; current->parent != nullptr; current = current->parent)
      path.push_back(current->childIndex + 1);
    std::reverse(path.begin(), path.end());
    return path;
  }

  // Sorts by module pair, with one row for each and the flows added in the order they came.
  void sumByModulePair(OutputModuleLinkFlows& links)
  {
    std::stable_sort(links.begin(), links.end(), [](const OutputModuleLinkFlow& lhs, const OutputModuleLinkFlow& rhs) { return lhs.first < rhs.first; });
    std::size_t numRows = 0;
    for (std::size_t i = 0; i < links.size(); ++i) {
      if (numRows > 0 && links[numRows - 1].first == links[i].first)
        links[numRows - 1].second += links[i].second;
      else
        links[numRows++] = links[i];
    }
    links.resize(numRows);
  }

  // Many links can join the same two modules, so sum them each time the storage is full.
  void addLinkFlow(OutputModuleLinkFlows& links, const OutputModuleLink& modulePair, double flow)
  {
    if (links.size() == links.capacity() && links.size() >= 1024) {
      sumByModulePair(links);
      if (links.size() > links.capacity() / 2)
        links.reserve(links.capacity() * 2);
    }
    links.emplace_back(modulePair, flow);
  }

} // namespace

OutputModuleLinks OutputView::moduleLinks()
{
  ModulePositions positions;
  const LeafPositions leafPositions(stateNodeTargets(), positions);
  OutputModuleLinks moduleLinks;
  const bool undirected = m_infomap.getConfig().isUndirectedClustering();

  // A link belongs to the lowest module that holds both of its ends, as a link
  // between the two children that they are in.
  const auto addLink = [&](const LeafPosition& sourceLeaf, const LeafPosition& targetLeaf, double flow) {
    auto sourceChildIndex = sourceLeaf.childIndex;
    auto targetChildIndex = targetLeaf.childIndex;
    const auto* sourceParent = sourceLeaf.parent;
    const auto* targetParent = targetLeaf.parent;

    while (sourceParent != targetParent) {
      const bool stepSource = sourceParent->depth >= targetParent->depth;
      const bool stepTarget = targetParent->depth >= sourceParent->depth;
      if (stepSource) {
        sourceChildIndex = sourceParent->childIndex;
        sourceParent = sourceParent->parent;
      }
      if (stepTarget) {
        targetChildIndex = targetParent->childIndex;
        targetParent = targetParent->parent;
      }
    }
    if (sourceChildIndex == targetChildIndex)
      return;

    if (sourceParent->links == nullptr)
      sourceParent->links = &moduleLinks[io::stringify(modulePath(*sourceParent), ":")];
    // An undirected link is stored in whichever direction the input listed it, so
    // aggregate it on the lower index first, as consolidateModules does. Otherwise one
    // module pair can be split over two opposite rows.
    auto modulePair = std::make_pair(sourceChildIndex + 1, targetChildIndex + 1);
    if (undirected && modulePair.first > modulePair.second)
      std::swap(modulePair.first, modulePair.second);
    addLinkFlow(*sourceParent->links, modulePair, flow);
  };

  PartitionSearch::EdgeScratch edgeScratch;
  for (auto& leaf : m_infomap.leafNodes()) {
    const auto& sourceLeaf = leafPositions.at(leaf->stateId);
    for (auto& link : m_infomap.search().outEdges(*leaf, edgeScratch)) {
      addLink(sourceLeaf, leafPositions.at(link.neighbour->stateId), link.flow);
    }
  }

  for (auto& module : moduleLinks)
    sumByModulePair(module.second);

  return moduleLinks;
}

bool OutputView::shouldIncludeLeaf(const InfoNode& node, OutputLeafPolicy filter) const
{
  const auto shouldHideBipartiteNodes = filter == OutputLeafPolicy::HideBipartite
      && m_infomap.getConfig().isBipartite() && m_infomap.getConfig().hideBipartiteNodes;

  return !shouldHideBipartiteNodes || node.physicalId < m_network.bipartiteStartId();
}

OutputLeafRow OutputView::leafRow(const InfoNode& node,
                                  const std::vector<unsigned int>& path,
                                  unsigned int moduleId,
                                  double modularCentrality) const
{
  return { node, path, moduleId, modularCentrality, node.stateId, node.physicalId, node.layerId, node.data.flow, nodeName(node) };
}

OutputTreeRow OutputView::treeRow(const InfoNode& node, unsigned int depth) const
{
  return { node, depth, node.stateId, node.physicalId, node.data.flow };
}

std::string OutputView::nodeName(const InfoNode& node) const
{
  const std::string* name = m_network.findName(node.physicalId);
  return name ? *name : io::stringify(node.physicalId);
}

} // namespace infomap
