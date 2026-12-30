/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULE_TREE_H_
#define MODULE_TREE_H_

#include "InfoEdge.h"
#include "InfoNode.h"
#include "LeafLevelEdges.h"
#include "ObjectPool.h"
#include "VirtualLeafEdges.h"

#include <cstddef>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

namespace infomap {

/**
 * The leaf nodes of a tree side by side in memory, in the order of the network.
 *
 * They are made once and destroyed together, wherever in the tree they are by then. So a leaf node
 * need not know where its memory comes from.
 */
class LeafStore {
public:
  LeafStore() = default;
  LeafStore(const LeafStore&) = delete;
  LeafStore& operator=(const LeafStore&) = delete;
  ~LeafStore() { clear(); }

  // Room for this many nodes, in place of those before
  void reset(std::size_t capacity);
  void clear() noexcept;

  template <typename... Args>
  InfoNode& add(Args&&... args)
  {
    if (m_size == m_capacity)
      throw std::length_error("LeafStore::add(): more leaf nodes than there is room for");
    auto* node = ::new (static_cast<void*>(begin() + m_size)) InfoNode(std::forward<Args>(args)...);
    node->m_isInLeafStore = true;
    ++m_size;
    return *node;
  }

  InfoNode* begin() const noexcept { return reinterpret_cast<InfoNode*>(m_storage.get()); }
  std::size_t capacity() const noexcept { return m_capacity; }

private:
  std::unique_ptr<unsigned char[]> m_storage;
  std::size_t m_capacity = 0;
  std::size_t m_size = 0;
};

// Leaf nodes or modules side by side in memory. The two differ in size, so it takes the type of
// them to go from one to the next.
struct NodeBlock {
  InfoNode* first = nullptr;
  std::size_t size = 0;
  bool isOfModules = false;

  // Precondition: the node is in the block
  template <typename Node>
  std::size_t placeOf(const InfoNode& node) const noexcept
  {
    return static_cast<std::size_t>(static_cast<const Node*>(&node) - static_cast<const Node*>(first));
  }
  std::size_t placeOf(const InfoNode& node) const noexcept { return isOfModules ? placeOf<ModuleNode>(node) : placeOf<InfoNode>(node); }

  bool holds(const InfoNode& node) const noexcept
  {
    return node.isModule() == isOfModules && &node >= first && placeOf(node) < size;
  }
};

/**
 * A partition of a network as a tree: the nodes of the network are its leaf nodes, first as
 * children of the root and then in modules.
 *
 * It owns all that the tree is made of: the memory of the nodes, the nodes, and the edges between
 * the leaf nodes. It knows nothing of the search that builds it.
 */
class ModuleTree {
public:
  ModuleTree() { m_root.usePool(m_modulePool); }

  // The nodes know their pool, and each other
  ModuleTree(const ModuleTree&) = delete;
  ModuleTree& operator=(const ModuleTree&) = delete;

  ModuleNode& root() noexcept { return m_root; }
  const ModuleNode& root() const noexcept { return m_root; }

  unsigned int numTopModules() const noexcept { return m_root.childDegree(); }
  bool haveModules() const noexcept { return !m_root.isLeaf() && !m_root.firstChild()->isLeaf(); }

  // The number of levels below the root in the deepest branch, 1 without modules
  unsigned int maxDepth() const;

  // Remove all modules, or all modules within the top modules. Returns the number of levels removed.
  unsigned int removeModules();
  unsigned int removeSubModules() noexcept;

  // Remove all nodes but the root. The leaf nodes keep no edges.
  void clear() noexcept;

  // ===================================================
  // Nodes
  // ===================================================

  // Room for that many more modules, side by side in memory
  void reserveModules(std::size_t numModules) { m_modulePool.reserve(numModules); }

  // A new module, for a place in this tree. It goes back to the pool of the tree when it is destroyed.
  template <typename... Args>
  ModulePtr makeModule(Args&&... args)
  {
    return own(m_modulePool.alloc(std::forward<Args>(args)...));
  }

  // The block of memory that a node of the tree lies in
  NodeBlock blockOf(const InfoNode& node) noexcept;

  // Merging leaves the few top modules spread over the memory of all modules that the first pass
  // made. Move them to a block of their own and give back the rest, if that is much. Returns
  // true if it moves them, and pointers to them are then no longer valid.
  bool gatherTopModules();

  // ===================================================
  // Leaf nodes
  // ===================================================

  // In the order of the network
  const std::vector<InfoNode*>& leafNodes() const noexcept { return m_leafNodes; }
  std::vector<InfoNode*>& leafNodes() noexcept { return m_leafNodes; }
  unsigned int numLeafNodes() const noexcept { return static_cast<unsigned int>(m_leafNodes.size()); }

  // Room for all leaf nodes. Not while there are any.
  void reserveLeafNodes(std::size_t numNodes);

  // Add a leaf node below the root
  template <typename... Args>
  InfoNode& addLeafNode(Args&&... args)
  {
    InfoNode& node = m_leafStore.add(std::forward<Args>(args)...);
    m_leafNodes.push_back(&node);
    return m_root.addChild(NodePtr(&node));
  }

  // Take the top modules as the leaf nodes, with their own nodes set aside, and then the other way
  // around. A module directly under the root is still there afterwards. Returns the number of
  // nodes that are leaf nodes again.
  void collapseTopModules();
  unsigned int expandCollapsedModules();
  bool haveCollapsedModules() const noexcept { return !m_collapsedLeafNodes.empty(); }

  // ===================================================
  // Edges between the leaf nodes
  // ===================================================

  // Room for the edges, by the number of them at each node. The caller then fills in all of them.
  void reserveLeafEdges(const std::vector<unsigned int>& outDegree, const std::vector<unsigned int>& inDegree);

  // Make them when asked for, from links in factored form. flowScale multiplies the flow of each.
  void useVirtualLeafEdges(std::shared_ptr<const VirtualLeafEdges::ImplicitLinks> links, double flowScale);

  // Read them from the leaf level of the columnar search
  void useLeafLevelEdges(std::shared_ptr<const ColumnarLevel> level);

  // Null if the leaf nodes store their edges, or have them from the other source
  const VirtualLeafEdges* virtualLeafEdges() const noexcept { return m_virtualLeafEdges.get(); }
  const LeafLevelEdges* leafLevelEdges() const noexcept { return m_leafLevelEdges.get(); }

  // The edges from a node, stored or not. Those that are not are written to the scratch space, and
  // are valid until it is used again.
  EdgeRange outEdges(InfoNode& node, VirtualLeafEdges::Scratch& scratch) const
  {
    if (m_virtualLeafEdges != nullptr && m_virtualLeafEdges->owns(node))
      return m_virtualLeafEdges->outEdges(node, scratch);
    if (m_leafLevelEdges != nullptr && m_leafLevelEdges->owns(node))
      return m_leafLevelEdges->outEdges(node, scratch);
    return node.outEdges();
  }

private:
  ModulePtr own(ModuleNode* module) noexcept
  {
    module->usePool(m_modulePool);
    return ModulePtr(module);
  }

  // The modules live in the pool, the leaf nodes in the store and their edges in the block, so all
  // three are declared before the root and outlive it
  ModulePool m_modulePool;
  LeafStore m_leafStore;
  std::unique_ptr<InfoEdge[]> m_leafEdges; // In one block instead of one for each node
  std::unique_ptr<const VirtualLeafEdges> m_virtualLeafEdges;
  std::unique_ptr<const LeafLevelEdges> m_leafLevelEdges;
  ModuleNode m_root;
  std::vector<InfoNode*> m_leafNodes;
  std::vector<InfoNode*> m_collapsedLeafNodes; // While the top modules are the leaf nodes
};

} // namespace infomap

#endif // MODULE_TREE_H_
