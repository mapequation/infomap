/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputModuleLinks.h"
#include "PartitionResult.h"
#include "../core/InfoNode.h"
#include "../core/iterators/InfomapIterator.h"
#include "../utils/convert.h"

#include <algorithm>
#include <cstddef>
#include <unordered_map>

namespace infomap {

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
      while (sibling->previous() != nullptr)
        sibling = sibling->previous();
      for (unsigned int index = 0; sibling != nullptr; sibling = sibling->next(), ++index) {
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

  struct Leaf {
    unsigned int stateId = 0;
    InfoNode* parent = nullptr;
    unsigned int childIndex = 0;
  };

  std::vector<Leaf> leavesByState(const PartitionResult& result, bool physicalLevel)
  {
    std::vector<Leaf> leaves;
    leaves.reserve(result.partition.leafNodes().size());
    if (physicalLevel) {
      for (InfomapIteratorPhysical it(&result.root(), 1); !it.isEnd(); ++it) {
        if (!it->isLeaf())
          continue;
        for (auto stateId : it->stateNodes())
          leaves.push_back({ stateId, it->parent(), it.childIndex() });
      }
      return leaves;
    }
    for (InfomapIterator it(&result.root(), 1); !it.isEnd(); ++it) {
      if (it->isLeaf())
        leaves.push_back({ it->stateId, it->parent(), it.childIndex() });
    }
    return leaves;
  }

  struct LeafPosition {
    const ModulePosition* parent = nullptr;
    unsigned int childIndex = 0;
  };

  // The position of each leaf by its state id, looked up for both ends of each link: in an
  // array when the ids leave few gaps, as they mostly do, and otherwise in a hash table.
  class LeafPositions {
  public:
    LeafPositions(const std::vector<Leaf>& leaves, ModulePositions& modules)
    {
      std::size_t numIds = 0;
      for (const auto& leaf : leaves)
        numIds = std::max(numIds, static_cast<std::size_t>(leaf.stateId) + 1);
      m_isDense = numIds <= 4 * leaves.size();
      if (m_isDense)
        m_byId.resize(numIds);
      else
        m_sparse.reserve(leaves.size());
      for (const auto& leaf : leaves) {
        const LeafPosition position { &modules.at(leaf.parent), leaf.childIndex };
        if (m_isDense)
          m_byId[leaf.stateId] = position;
        else
          m_sparse[leaf.stateId] = position;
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

OutputModuleLinks aggregateModuleLinks(const PartitionResult& result, bool physicalLevel)
{
  ModulePositions positions;
  const LeafPositions leafPositions(leavesByState(result, physicalLevel), positions);
  OutputModuleLinks moduleLinks;
  const bool undirected = result.config().isUndirectedClustering();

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
  for (auto& leaf : result.partition.leafNodes()) {
    const auto& sourceLeaf = leafPositions.at(leaf->stateId);
    for (auto& link : result.partition.outEdges(*leaf, edgeScratch)) {
      addLink(sourceLeaf, leafPositions.at(link.neighbour->stateId), link.flow);
    }
  }

  for (auto& module : moduleLinks)
    sumByModulePair(module.second);

  return moduleLinks;
}

} // namespace infomap
