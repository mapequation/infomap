/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULE_TREE_H_
#define MODULE_TREE_H_

#include "EdgeScratch.h"
#include "FlowData.h"
#include "InfoEdge.h"
#include "InfoNode.h"
#include "LeafData.h"
#include "LeafIds.h"
#include "LeafLevelEdges.h"
#include "ObjectPool.h"
#include "VirtualLeafEdges.h"
#include "../network/MemoryTeleportation.h"

#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

/**
 * A partition of a network as a tree: the nodes of the network are its leaf nodes, first as
 * children of the root and then in modules.
 *
 * It owns all that the tree is made of: the memory of the nodes, the nodes, what is known of the
 * leaf nodes beside them, and the edges between them. It knows nothing of the search that builds it.
 */
class ModuleTree {
public:
  ModuleTree() { m_root.ensureModule().pool = &m_nodePool; }
  ~ModuleTree() { clear(); }

  // The nodes know their pool, and each other
  ModuleTree(const ModuleTree&) = delete;
  ModuleTree& operator=(const ModuleTree&) = delete;

  InfoNode& root() noexcept { return m_root; }
  const InfoNode& root() const noexcept { return m_root; }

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

  // Room for that many more nodes, side by side in memory
  void reserveNodes(std::size_t numNodes) { m_nodePool.reserve(numNodes); }

  // A new module, for a place in this tree. It goes back to the pool of the tree when it is destroyed.
  NodePtr makeModule(const FlowData& flow = {}) { return InfoNode::newModule(flow, &m_nodePool); }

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

  // Room for all leaf nodes, side by side in memory. Not while there are any.
  void reserveLeafNodes(std::size_t numNodes);

  // Add a leaf node below the root. Wherever in the tree the leaf nodes are by then, clear()
  // destroys them.
  template <typename... Args>
  InfoNode& addLeafNode(Args&&... args)
  {
    m_leafNodes.push_back(nullptr); // Before the node, which it then has room for
    InfoNode& node = *m_nodePool.allocInNewChunk(std::forward<Args>(args)...);
    m_leafNodes.back() = &node;
    node.markAsLeafOfTree();
    node.number = numLeafNodes() - 1;
    return m_root.addChild(NodePtr(&node));
  }

  // What is known of the leaf nodes that is not in them
  LeafData& leafData() noexcept { return m_leafData; }
  const LeafData& leafData() const noexcept { return m_leafData; }

  // Their ids in the network. While the top modules are the leaf nodes, each has its number as its id.
  const LeafIds& leafIds() const noexcept { return m_leafNodesAreModules ? m_collapsedIds : m_leafData.ids(); }

  // Take the top modules as the leaf nodes, with their own nodes set aside, and then the other way
  // around. A module directly under the root is still there afterwards. Returns the number of
  // nodes that are leaf nodes again.
  void collapseTopModules();
  unsigned int expandCollapsedModules();
  bool haveCollapsedModules() const noexcept { return !m_collapsedLeafNodes.empty(); }

  // ===================================================
  // Any node of the tree
  // ===================================================

  // A module has these in the node, and a leaf node has them in leafData()

  // What the objective keeps of a node besides its flow, on the few networks where it does
  const ObjectiveExtras& extras(const InfoNode& node) const noexcept { return node.isModule() ? node.extras() : m_leafData.extras(node.number); }
  ObjectiveExtras& ensureExtras(InfoNode& node) { return node.isModule() ? node.ensureExtras() : m_leafData.ensureExtras(node.number, m_leafNodes.capacity()); }

  // The recorded teleportation, and the flow with it
  TeleportFlow teleportFlow(const InfoNode& node) const noexcept { return node.isModule() ? node.teleport() : m_leafData.teleportFlow(node.number); }
  FlowData flowOf(const InfoNode& node) const noexcept { return FlowData(node.data, teleportFlow(node)); }

  // Add those of a node in the memory teleportation to a list, which then needs sumParts()
  void addTeleportParts(const InfoNode& node, MemoryTeleportation::Parts& parts) const;

  // Number nodes that have edges to each other only, all leaf nodes or all top modules, by their
  // places in the list, and let their edges follow
  static void numberNodes(const std::vector<InfoNode*>& nodes);

  /**
   * Lets a search for modules of the top modules read their edges, instead of having a copy, for as
   * long as this exists. The copy would take as much memory as those edges do, right where the
   * first pass over the leaf nodes has left the most of them.
   *
   * A copy has the in-edges of a module in the order of the tree, and the module has them in the
   * order of the indices that consolidateModules() gave the modules. The search adds the flow up in
   * that order, so another one rounds differently and can end in other modules. The in-edges are
   * therefore put in the order of the tree here, and back again afterwards.
   *
   * To make right after consolidateModules(), while the modules have those indices.
   */
  class LentModuleEdges {
  public:
    explicit LentModuleEdges(ModuleTree& tree);
    ~LentModuleEdges();
    LentModuleEdges(const LentModuleEdges&) = delete;
    LentModuleEdges& operator=(const LentModuleEdges&) = delete;

  private:
    // Write the in-edges anew from the out-edges, in the order that the modules are listed in
    void writeInEdges(const std::vector<InfoNode*>& modules);

    ModuleTree& m_tree;
    std::vector<InfoNode*> m_modulesByIndex; // Those with edges
    std::vector<InfoEdge*> m_nextInEdge; // Of each module, by its number
  };
  bool lendsModuleEdges() const noexcept { return m_lendsModuleEdges; }

  // ===================================================
  // Edges between the leaf nodes
  // ===================================================

  // The leaf nodes store their edges, or the tree makes them when asked for, from the network or
  // from the columnar search. Choose with one of the functions here, once all leaf nodes are there.

  // Room for the edges, by the number of them at each node: those of one node after those of the
  // node before, and its out-edges before its in-edges. The caller then fills in all of them.
  InfoEdge* reserveLeafEdges(const std::vector<unsigned int>& outDegree, const std::vector<unsigned int>& inDegree);

  // Read the edges that another tree of the same network stores, which also lets go of them later.
  // They do not change, so threads can have a tree each and share the edges.
  void shareLeafEdges(const ModuleTree& other);

  // Make them when asked for, from links in factored form. flowScale multiplies the flow of each.
  void useVirtualLeafEdges(std::shared_ptr<const VirtualLeafEdges::ImplicitLinks> links, std::shared_ptr<const VirtualLeafEdges::ImplicitLinks::FlowScales> flow, double flowScale);

  // Read them from the leaf level of the columnar search
  void useLeafLevelEdges(std::shared_ptr<const ColumnarLevel> level);

  // Which of the three it is
  bool storesLeafEdges() const noexcept { return m_leafEdges != nullptr; }
  bool haveVirtualLeafEdges() const noexcept { return m_virtualLeafEdges != nullptr; }
  bool haveLeafLevelEdges() const noexcept { return m_leafLevelEdges != nullptr; }

  // The same for one node of the tree. A module stores its edges in all three.
  bool hasVirtualEdges(const InfoNode& node) const noexcept { return haveVirtualLeafEdges() && node.isLeafOfTree(); }
  bool hasLeafLevelEdges(const InfoNode& node) const noexcept { return haveLeafLevelEdges() && node.isLeafOfTree(); }

  // The edges of any node of the tree, stored or not. Those that are not are written to the scratch
  // space, and are valid until it is used again. The scope is for virtual leaf edges.
  EdgeRange outEdges(InfoNode& node, EdgeScratch& scratch, EdgeScope scope = EdgeScope::All) const
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->outEdges(node.number, scratch, scope);
    if (hasLeafLevelEdges(node))
      return m_leafLevelEdges->outEdges(node.number, scratch);
    return node.outEdges();
  }
  EdgeRange inEdges(InfoNode& node, EdgeScratch& scratch, EdgeScope scope = EdgeScope::All) const
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->inEdges(node.number, scratch, scope);
    if (hasLeafLevelEdges(node))
      return m_leafLevelEdges->inEdges(node.number, scratch);
    return node.inEdges();
  }
  unsigned int outDegree(const InfoNode& node, EdgeScope scope = EdgeScope::All) const noexcept
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->outDegree(node.number, scope);
    if (hasLeafLevelEdges(node))
      return m_leafLevelEdges->outDegree(node.number);
    return node.outDegree();
  }
  unsigned int inDegree(const InfoNode& node, EdgeScope scope = EdgeScope::All) const noexcept
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->inDegree(node.number, scope);
    if (hasLeafLevelEdges(node))
      return m_leafLevelEdges->inDegree(node.number);
    return node.inDegree();
  }

private:
  // The nodes live in the pool and the leaf nodes have their edges in the block, so both are
  // declared before the root and outlive it
  NodePool m_nodePool;
  LeafData m_leafData;
  LeafIds m_collapsedIds; // Of the top modules while they are the leaf nodes
  std::shared_ptr<InfoEdge> m_leafEdges; // In one block instead of one for each node
  std::unique_ptr<const VirtualLeafEdges> m_virtualLeafEdges;
  std::unique_ptr<const LeafLevelEdges> m_leafLevelEdges;
  InfoNode m_root;
  std::vector<InfoNode*> m_leafNodes;
  std::vector<InfoNode*> m_collapsedLeafNodes; // While the top modules are the leaf nodes
  bool m_leafNodesAreModules = false; // Between collapseTopModules() and expandCollapsedModules()
  bool m_lendsModuleEdges = false; // See LentModuleEdges
};

} // namespace infomap

#endif // MODULE_TREE_H_
