/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputModuleLinks.h"
#include "PartitionResult.h"
#include "../core/EdgeScratch.h"
#include "../core/InfoNode.h"
#include "../core/LeafIds.h"
#include "../core/iterators/InfomapIterator.h"
#include "../utils/convert.h"

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace infomap {

namespace {

  // Where a module sits in the tree. Reading its index or depth off the tree walks
  // the siblings at every level, which is too slow to do for each link.
  struct ModulePosition {
    ModulePosition* parent = nullptr; // null for the root
    const InfoNode* module = nullptr;
    unsigned int childIndex = 0;
    unsigned int depth = 0;
    OutputModuleLinks* links = nullptr; // set by the first link within the module
  };

  class ModulePositions {
  public:
    ModulePosition& at(const InfoNode* module)
    {
      const auto known = m_positions.find(module);
      if (known != m_positions.end())
        return known->second;

      if (module->isRoot()) {
        auto& root = m_positions[module];
        root.module = module;
        return root;
      }

      // Number all the siblings in one walk.
      const InfoNode& parentModule = *module->parent();
      ModulePosition& parent = at(&parentModule);
      unsigned int index = 0;
      for (const InfoNode& sibling : parentModule) {
        auto& position = m_positions[&sibling];
        position.parent = &parent;
        position.module = &sibling;
        position.childIndex = index++;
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
    leaves.reserve(result.tree().leafNodes().size());
    if (physicalLevel) {
      for (InfomapIteratorPhysical it(result.tree(), 1); !it.isEnd(); ++it) {
        if (!it->isLeaf())
          continue;
        for (auto stateId : it->stateNodes())
          leaves.push_back({ stateId, it->parent(), it.childIndex() });
      }
      return leaves;
    }
    for (InfomapIterator it(result.tree(), 1); !it.isEnd(); ++it) {
      if (it->isLeaf())
        leaves.push_back({ it->stateId, it->parent(), it.childIndex() });
    }
    return leaves;
  }

  struct LeafPosition {
    ModulePosition* parent = nullptr;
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

  // The innermost module with both ends of a link, and the child of it that each end is in or is
  struct CommonModule {
    ModulePosition* module = nullptr;
    unsigned int sourceChild = 0;
    unsigned int targetChild = 0;
  };

  CommonModule findCommonModule(const LeafPosition& source, const LeafPosition& target)
  {
    LeafPosition from = source;
    LeafPosition to = target;
    while (from.parent != to.parent) {
      const bool stepSource = from.parent->depth >= to.parent->depth;
      const bool stepTarget = to.parent->depth >= from.parent->depth;
      if (stepSource)
        from = { from.parent->parent, from.parent->childIndex };
      if (stepTarget)
        to = { to.parent->parent, to.parent->childIndex };
    }
    return { from.parent, from.childIndex, to.childIndex };
  }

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
  void sumByModulePair(OutputModuleLinks& links)
  {
    std::stable_sort(links.begin(), links.end(), [](const OutputModuleLink& lhs, const OutputModuleLink& rhs) { return std::tie(lhs.source, lhs.target) < std::tie(rhs.source, rhs.target); });
    std::size_t numRows = 0;
    for (std::size_t i = 0; i < links.size(); ++i) {
      if (numRows > 0 && links[numRows - 1].source == links[i].source && links[numRows - 1].target == links[i].target)
        links[numRows - 1].flow += links[i].flow;
      else
        links[numRows++] = links[i];
    }
    links.resize(numRows);
  }

  // An undirected link is stored in whichever direction the input listed it, so aggregate it on the
  // lower index first, as consolidateModules does. Otherwise one module pair can be split over two
  // opposite rows.
  OutputModuleLink linkBetweenChildren(const CommonModule& common, double flow, bool undirected)
  {
    OutputModuleLink link { common.sourceChild + 1, common.targetChild + 1, flow };
    if (undirected && link.source > link.target)
      std::swap(link.source, link.target);
    return link;
  }

  // Many links can join the same two modules, so sum them each time the storage is full.
  void addLinkFlow(OutputModuleLinks& links, const OutputModuleLink& link)
  {
    if (links.size() == links.capacity() && links.size() >= 1024) {
      sumByModulePair(links);
      if (links.size() > links.capacity() / 2)
        links.reserve(links.capacity() * 2);
    }
    links.push_back(link);
  }

} // namespace

OutputModuleLinksByPath aggregateModuleLinks(const PartitionResult& result, bool physicalLevel)
{
  ModulePositions positions;
  const LeafPositions leafPositions(leavesByState(result, physicalLevel), positions);
  OutputModuleLinksByPath moduleLinks;
  const bool undirected = result.config().isUndirectedClustering();

  const auto addLink = [&](const LeafPosition& sourceLeaf, const LeafPosition& targetLeaf, double flow) {
    const CommonModule common = findCommonModule(sourceLeaf, targetLeaf);
    if (common.sourceChild == common.targetChild)
      return;
    auto*& links = common.module->links;
    if (links == nullptr)
      links = &moduleLinks[text::stringify(modulePath(*common.module), ":")];
    addLinkFlow(*links, linkBetweenChildren(common, flow, undirected));
  };

  EdgeScratch edgeScratch;
  const LeafIds& leafIds = result.tree().leafIds();
  for (InfoNode* leaf : result.tree().leafNodes()) {
    const auto& sourceLeaf = leafPositions.at(leafIds.stateId(leaf->number));
    for (auto& link : result.tree().outEdges(*leaf, edgeScratch)) {
      addLink(sourceLeaf, leafPositions.at(leafIds.stateId(link.neighbour)), link.flow());
    }
  }

  for (auto& module : moduleLinks)
    sumByModulePair(module.second);

  return moduleLinks;
}

} // namespace infomap
