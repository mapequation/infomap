/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFONODE_H_
#define INFONODE_H_

#include "FlowData.h"
#include "InfoEdge.h"
#include "ObjectPool.h"
#include "iterators/treeIterators.h"
#include "MetaCollection.h"
#include "../network/MemoryTeleportation.h"
#include "../utils/Range.h"

#include <stdexcept>
#include <memory>
#include <utility>
#include <ostream>
#include <vector>

namespace infomap {

// Internal allocation plumbing
class InfoNode;

template <typename T>
class ObjectPool;
using NodePool = ObjectPool<InfoNode>;

// Gives a node back to where it came from: a module to its pool or the heap, and a leaf node to the
// heap. The leaf nodes of a ModuleTree stay, as the tree destroys those together.
struct NodeDeleter {
  void operator()(InfoNode* node) const noexcept;
};

// Owns a node that is not in a tree, together with everything below it
using NodePtr = std::unique_ptr<InfoNode, NodeDeleter>;

/**
 * The children of a node. The list owns them: they are destroyed with it.
 *
 * The links between the siblings are in the nodes, so the list takes no memory for each child. A
 * module can be put in or taken out without a search for it, as it links both ways. A leaf node links
 * only to the next sibling, since leaf nodes are never taken out one by one.
 */
class ChildList {
public:
  ChildList() = default;
  ChildList(ChildList&& other) noexcept { swap(other); }
  ChildList& operator=(ChildList&& other) noexcept
  {
    ChildList(std::move(other)).swap(*this);
    return *this;
  }
  ~ChildList() { clear(); }

  InfoNode* first() const noexcept { return m_first; }
  InfoNode* last() const noexcept { return m_last; }
  unsigned int size() const noexcept { return m_size; }
  bool empty() const noexcept { return m_first == nullptr; }

  void swap(ChildList& other) noexcept
  {
    std::swap(m_first, other.m_first);
    std::swap(m_last, other.m_last);
    std::swap(m_size, other.m_size);
  }

  // Destroy the children, and all below them
  void clear() noexcept;

  void append(NodePtr child) noexcept;

  // Put all children of another list last, or first
  void append(ChildList&& other) noexcept;
  void prepend(ChildList&& other) noexcept;

  // Put the children of a list where a child is, and take that one out. It still knows its place,
  // so that putBack() can undo it.
  NodePtr replace(InfoNode& child, ChildList&& children) noexcept;
  ChildList putBack(NodePtr child, InfoNode* first, InfoNode* last, unsigned int numChildren) noexcept;

  // Let go of the children without destroying them. Only for a caller that owns them from here.
  void release() noexcept
  {
    m_first = nullptr;
    m_last = nullptr;
    m_size = 0;
  }

private:
  // Make the neighbours of a chain of siblings, or the ends of the list, link to it
  void linkIn(InfoNode* previous, InfoNode* first, InfoNode* last, InfoNode* next) noexcept;
  static void setPrevious(InfoNode& node, InfoNode* previous) noexcept;

  InfoNode* m_first = nullptr;
  InfoNode* m_last = nullptr;
  unsigned int m_size = 0;
};

/**
 * A module that liftChildrenIntoParent() has taken out of the tree, with its children in its
 * place. The module is destroyed with this, unless restore() puts it back. Nothing else may
 * change the children of the parent before that.
 */
class LiftedModule {
public:
  LiftedModule(NodePtr module, InfoNode* firstChild, InfoNode* lastChild, unsigned int numChildren) noexcept;

  // Take the children back, and put the module where it was
  void restore() noexcept;

private:
  NodePtr m_module;
  InfoNode* m_firstChild;
  InfoNode* m_lastChild;
  unsigned int m_numChildren;
};

/**
 * The out-edges and in-edges of a node in one block, the out-edges first.
 *
 * The numbers of edges are known before the edges are, so the block has no slack. It belongs to the
 * node, or it is a part of a larger one for all leaf nodes of a tree. Trees of the same network can
 * share that one, and a module can lend its block to the leaf node that stands for it in the search
 * for modules of modules. So only a block of its own can be changed after it is filled in.
 */
class NodeEdges {
public:
  // As there are flags beside the degrees
  static constexpr unsigned int maxDegree = (1U << 31U) - 1;

  NodeEdges() noexcept : m_outDegree(0), m_ownsBlock(0), m_inDegree(0), m_isLeafOfTree(0) {}
  NodeEdges(NodeEdges&& other) noexcept : NodeEdges() { swap(other); }
  NodeEdges& operator=(NodeEdges&& other) noexcept
  {
    NodeEdges(std::move(other)).swap(*this);
    return *this;
  }
  ~NodeEdges()
  {
    if (m_ownsBlock)
      delete[] m_block;
  }

  void swap(NodeEdges& other) noexcept;

  EdgeRange out() const noexcept { return { m_block, m_block + m_outDegree }; }
  EdgeRange in() const noexcept { return { m_block + m_outDegree, m_block + m_outDegree + m_inDegree }; }
  unsigned int outDegree() const noexcept { return m_outDegree; }
  unsigned int inDegree() const noexcept { return m_inDegree; }

  // The edges of a block of its own, to change them
  Range<InfoEdge*> ownOut();
  Range<InfoEdge*> ownIn();

  // Take this many edges at the front of a block that outlives this. Returns the rest of it.
  InfoEdge* useBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges);

  // Read the edges of another node, which outlive this
  void share(const NodeEdges& other) { useBlock(other.m_block, other.m_outDegree, other.m_inDegree); }

  // Have this many edges in a block of its own, for the caller to fill in
  void make(unsigned int numOutEdges, unsigned int numInEdges);

  // One edge more, which takes a new block. Only for a few edges.
  void addOut(const InfoEdge& edge);
  void addIn(const InfoEdge& edge);

private:
  friend class InfoNode;

  static void checkDegrees(unsigned int numOutEdges, unsigned int numInEdges);

  InfoEdge* m_block = nullptr;
  unsigned int m_outDegree : 31;
  unsigned int m_ownsBlock : 1;
  unsigned int m_inDegree : 31;
  // Of the node and not of its edges, which it keeps here as there is room
  unsigned int m_isLeafOfTree : 1; // Whether it is destroyed with the other leaf nodes of a ModuleTree
};

// What an objective keeps of a node besides its flow. The tree copies, moves and clears all of it
// alike, so a new field is only added here. One that few objectives have goes in ObjectiveExtras.
struct ObjectiveData {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Lossy map equation leaf aggregates, additive over contained leaf nodes:
  // sum of p_alpha * h_alpha (share of the Markov entropy rate) and sum of plogp(p_alpha).
  double lossyEntropy = 0.0;
  double lossyFlowLogFlow = 0.0;
#endif

  void clear() noexcept { *this = {}; }
};

// The part of it that is allocated out-of-line, only when meta-data or the regularized flow of a
// higher-order network is active. No other run allocates this, so a node pays only the owning pointer.
struct ObjectiveExtras {
  std::vector<int> metaData; // Categorical value for each meta data dimension
  std::vector<LayerTeleFlowData> layerTeleFlowData; // For regularized multilayer flow
  MemoryTeleportation::Parts teleportParts; // For modules; regularized flow of a memory network only
  std::unique_ptr<MetaCollection> metaCollection; // For modules; meta data only

  ObjectiveExtras() = default;
  ObjectiveExtras(const ObjectiveExtras& other);
  ObjectiveExtras& operator=(const ObjectiveExtras& other) { return *this = ObjectiveExtras(other); }
  ObjectiveExtras(ObjectiveExtras&&) noexcept = default;
  ObjectiveExtras& operator=(ObjectiveExtras&&) noexcept = default;
  ~ObjectiveExtras() = default;

  static const ObjectiveExtras& none() noexcept
  {
    static const ObjectiveExtras none;
    return none;
  }

  bool empty() const noexcept { return metaData.empty() && layerTeleFlowData.empty() && teleportParts.empty() && metaCollection == nullptr; }
};

// All that few modules have
struct ModuleExtras : ObjectiveExtras {
  ChildList collapsedChildren;
  InfoNode* owner = nullptr; // For the root of a sub-network, the module that it is a copy of
};

/**
 * What a module has besides what every node has. A leaf node has none of it, and most nodes are
 * leaf nodes.
 */
struct ModulePart {
  ChildList children;
  std::vector<PhysData> physicalNodes; // Empty except on networks with state nodes
  double codelength = 0.0;
  InfoNode* previous = nullptr; // sibling, for the module to be replaced by its children
  TeleportFlow teleport; // The sum of that of its nodes
  std::unique_ptr<ModuleExtras> extras;
  NodePool* pool = nullptr; // Where the module was allocated and new ones below it are, or null for the heap
};

/**
 * A node of the module tree: the root, a module or a leaf.
 *
 * A module owns its children, and those that collapseChildren() has set aside. A NodePtr owns a node
 * that is not in a tree, so a node always has one owner: it goes from a NodePtr to its parent with
 * addChild(), and back with the functions that take it out. All pointers to other nodes that a
 * node hands out are without ownership. A node also owns its list of edges, but not its neighbours.
 *
 * Only the functions of the node change the tree. A copy of a node is a leaf node that is not in the
 * tree: it knows the parent of the original but has no siblings or links. So the copy of a module is
 * one node that stands for the module, as in the search for super modules.
 */
class InfoNode {
public:
  using child_iterator = ChildIterator<InfoNode*>;
  using const_child_iterator = ChildIterator<const InfoNode*>;

  // The search reads the fields up to the edges at every visit
  NodeFlow data;
  unsigned int index = 0; // Temporary index used in finding best module
  unsigned int number = 0; // Its place in the network that its edges are part of. They know it by this.

private:
  NodeEdges m_edges;

  InfoNode* m_parent = nullptr;
  InfoNode* m_next = nullptr; // sibling
  std::unique_ptr<ModulePart> m_module; // Null for a leaf node

public:
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  ObjectiveData objectiveData;
#endif

  InfoNode() = default;
  InfoNode(const NodeFlow& flow, unsigned int number = 0) : data(flow), number(number) {}

  InfoNode(const InfoNode& other)
      : data(other.data),
        index(other.index),
        number(other.number),
        m_parent(other.m_parent)
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
        ,
        objectiveData(other.objectiveData)
#endif
  {
  }

  InfoNode& operator=(const InfoNode&) = delete;

  // ---------------------------- Module ----------------------------

  // Whether it has what only modules have. A leaf node becomes a module when it is given any of it.
  bool isModule() const noexcept { return m_module != nullptr; }

  // Make this a module, if it is a leaf node until now
  ModulePart& ensureModule()
  {
    if (!m_module)
      makeModule(std::make_unique<ModulePart>());
    return *m_module;
  }

  // As a new module with this flow, which goes back to the pool when it is destroyed. New modules
  // below it are from there too.
  static NodePtr newModule(const FlowData& flow = {}, NodePool* pool = nullptr);

  // With the recorded teleportation, which a leaf node does not know (see ModuleTree::flowOf())
  FlowData flowData() const noexcept { return FlowData(data, teleport()); }
  TeleportFlow teleport() const noexcept { return m_module ? m_module->teleport : TeleportFlow(); }
  TeleportFlow& ensureTeleport() { return ensureModule().teleport; }

  // What the module adds to the codelength of the tree, for its own codebook
  double codelength() const noexcept { return m_module ? m_module->codelength : 0.0; }
  void setCodelength(double value) { ensureModule().codelength = value; }

  // Take what the objective keeps of another module. A module of a sub-search gives it to the one
  // that is made from it in the main tree, where the objective reads it to price the module.
  void copyObjectiveData(const InfoNode& other);

  // What it has of that out-of-line. Empty until ensureExtras() is called.
  const ObjectiveExtras& extras() const noexcept { return moduleExtras() ? *moduleExtras() : ObjectiveExtras::none(); }
  ObjectiveExtras& ensureExtras() { return ensureModuleExtras(); }

  // On networks with state nodes: the physical nodes of the state nodes within, with their flow
  const std::vector<PhysData>& physicalNodes() const noexcept
  {
    static const std::vector<PhysData> none;
    return m_module ? m_module->physicalNodes : none;
  }
  std::vector<PhysData>& ensurePhysicalNodes() { return ensureModule().physicalNodes; }
  void addPhysicalNode(unsigned int physicalIndex, double flow) { ensurePhysicalNodes().emplace_back(physicalIndex, flow); }

  InfoNode* collapsedFirstChild() const noexcept { return moduleExtras() ? moduleExtras()->collapsedChildren.first() : nullptr; }
  InfoNode* collapsedLastChild() const noexcept { return moduleExtras() ? moduleExtras()->collapsedChildren.last() : nullptr; }

  // ---------------------------- Tree ----------------------------

  InfoNode* parent() const noexcept { return m_parent; }
  InfoNode* previous() const noexcept; // sibling. Only a module knows it, and a leaf node looks for itself.
  InfoNode* next() const noexcept { return m_next; } // sibling
  InfoNode* firstChild() const noexcept { return m_module ? m_module->children.first() : nullptr; }
  InfoNode* lastChild() const noexcept { return m_module ? m_module->children.last() : nullptr; }

  // For the root of a sub-network, the module of the parent network that it is a copy of
  InfoNode* owner() const noexcept { return moduleExtras() ? moduleExtras()->owner : nullptr; }
  void setOwner(InfoNode& module) { ensureModuleExtras().owner = &module; }

  // ---------------------------- Ranges ----------------------------
  // For range-based for loops and the standard algorithms

  // A node is the range of its children
  child_iterator begin() noexcept { return { this }; }
  child_iterator end() noexcept { return {}; }
  const_child_iterator begin() const noexcept { return { this }; }
  const_child_iterator end() const noexcept { return {}; }

  // This module and those below it, each before the modules within it
  Range<ModuleIterator<InfoNode*>> modules() noexcept { return { { this }, {} }; }
  Range<ModuleIterator<const InfoNode*>> modules() const noexcept { return { { this }, {} }; }

  // The leaf nodes below this node, or the node itself if it is one
  Range<LeafNodeIterator<InfoNode*>> leafNodes() noexcept { return { { this }, {} }; }

  // All nodes from this one down, each after its children
  Range<PostDepthFirstIterator<InfoNode*>> postOrder() noexcept { return { { this }, {} }; }

  EdgeRange outEdges() noexcept { return m_edges.out(); }
  EdgeRange inEdges() noexcept { return m_edges.in(); }

  // Ask for the parts of the node a visit in the search reads: the flow and the module index
  // at the start, and the place and number of the edges
  INFOMAP_ALWAYS_INLINE void prefetch() const noexcept
  {
    INFOMAP_PREFETCH(this);
  }

  INFOMAP_ALWAYS_INLINE void prefetchModule() const noexcept { INFOMAP_PREFETCH(m_module.get()); }

  // Ask for the links to the rest of the tree too
  INFOMAP_ALWAYS_INLINE void prefetchAll() const noexcept
  {
    prefetch();
    INFOMAP_PREFETCH(&m_next);
  }

  INFOMAP_ALWAYS_INLINE void prefetchEdges() noexcept { INFOMAP_PREFETCH(m_edges.out().begin()); }

  // ---------------------------- Capacity ----------------------------

  unsigned int childDegree() const noexcept { return m_module ? m_module->children.size() : 0; }

  // A module without children counts as a leaf node too, as when they are set aside
  bool isLeaf() const noexcept { return firstChild() == nullptr; }

  // The children of a module are all leaves or all modules
  bool isLeafModule() const noexcept { return !isLeaf() && firstChild()->isLeaf(); }

  bool isRoot() const noexcept { return m_parent == nullptr; }

  unsigned int depth() const noexcept;

  unsigned int firstDepthBelow() const noexcept;

  bool isDangling() const noexcept { return m_edges.outDegree() == 0; }

  unsigned int outDegree() const noexcept { return m_edges.outDegree(); }

  unsigned int inDegree() const noexcept { return m_edges.inDegree(); }

  unsigned int degree() const noexcept { return outDegree() + inDegree(); }

  // ---------------------------- Order ----------------------------
  bool isFirst() const noexcept { return !m_parent || m_parent->firstChild() == this; }

  bool isLast() const noexcept { return !m_parent || m_parent->lastChild() == this; }

  unsigned int childIndex() const noexcept;

  // Generate 1-based tree path
  std::vector<unsigned int> calculatePath() const noexcept;

  // ---------------------------- Operators ----------------------------

  bool operator==(const InfoNode& rhs) const noexcept { return this == &rhs; }

  bool operator!=(const InfoNode& rhs) const noexcept { return this != &rhs; }

  friend std::ostream& operator<<(std::ostream& out, const InfoNode& node) noexcept
  {
    if (node.isLeaf())
      out << "[" << node.number << "]";
    else
      out << "[module]";
    return out;
  }

  // ---------------------------- Mutators ----------------------------

  void sortChildrenOnFlow(bool recurse = true) noexcept;

  /**
   * Move the active child chain to the collapsed child chain without deleting
   * it. The node owns the collapsed chain until expandChildren() restores it or
   * deleteChildren()/destruction deletes it.
   * @return the number of children collapsed
   */
  unsigned int collapseChildren();

  /**
   * Move the collapsed child chain back to the active child chain.
   * @return the number of collapsed children expanded
   */
  unsigned int expandChildren();

  // Take over a node, as the last child. Returns it.
  InfoNode& addChild(NodePtr child);

  // Take out all children, in their order
  std::vector<NodePtr> takeChildren();

  /**
   * Take out all children of some nodes, given as a list of those children. Going through the list
   * is much faster than following the children from sibling to sibling through memory. They still
   * know the parent they had.
   */
  static std::vector<NodePtr> takeFromParents(const std::vector<InfoNode*>& children);

  /**
   * Forget the parent and siblings, for a node that they have let go of. They are not told.
   */
  void forgetPlace() noexcept;

  /**
   * Destroy the modules between this root and all its leaf nodes, and make those the children of
   * the root in the order of the list.
   */
  void removeModulesOf(const std::vector<InfoNode*>& leafNodes);

  /**
   * If not already having a single child, replace children
   * with a single new module, assuming grandchildren.
   * @return the single child
   */
  InfoNode& replaceChildrenWithOneNode();

  /**
   * @return 1 if the node is removed, otherwise 0
   */
  unsigned int replaceWithChildren() noexcept;

  // Tree surgery for the search
  // Put the children of this module in its place in the parent. Not for a root or a leaf node.
  LiftedModule liftChildrenIntoParent() noexcept;

  //! Move the children of another module before this module's own. Leaves the other without children.
  void prependChildrenOf(InfoNode& module);

  //! Move the children of another module after this module's own. Leaves the other without children.
  void appendChildrenOf(InfoNode& module);

  //! Hand everything this node holds, and its place below its parent, over to a new node. Returns
  //! this node, on its own and empty. The edges of its neighbours still point to it.
  NodePtr moveTo(NodePtr newNode) noexcept;

  //! Make this module as a newly allocated one, except for its children and its place in the tree.
  void renew(const FlowData& flowData) noexcept;

  /**
   * @return The number of children removed
   */
  unsigned int replaceChildrenWithGrandChildren() noexcept;

  /**
   * Delete active and collapsed child chains owned by this node.
   */
  void deleteChildren() noexcept;

  // The edges of a node that has none: as the front of a block that outlives the node, of which
  // the rest is returned, or as a block of its own for the caller to fill in
  InfoEdge* useEdgeBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges) { return m_edges.useBlock(block, numOutEdges, numInEdges); }
  void makeEdges(unsigned int numOutEdges, unsigned int numInEdges) { m_edges.make(numOutEdges, numInEdges); }
  Range<InfoEdge*> ownOutEdges() { return m_edges.ownOut(); }
  Range<InfoEdge*> ownInEdges() { return m_edges.ownIn(); }

  // Read the edges of another node, which outlive this one
  void shareEdgesOf(const InfoNode& other) { m_edges.share(other.m_edges); }

  /**
   * List a link from this node to target at both ends.
   */
  void addOutEdge(InfoNode& target, double flow)
  {
    m_edges.addOut({ target.number, flow });
    target.m_edges.addIn({ number, flow });
  }

private:
  friend struct NodeDeleter;
  friend class ChildList;
  friend class LiftedModule;
  friend class ModuleTree;

  void adoptChildren() noexcept;
  void makeModule(std::unique_ptr<ModulePart> part) noexcept;

  ModuleExtras* moduleExtras() const noexcept { return m_module ? m_module->extras.get() : nullptr; }
  ModuleExtras& ensureModuleExtras()
  {
    auto& extras = ensureModule().extras;
    if (!extras)
      extras = std::make_unique<ModuleExtras>();
    return *extras;
  }

  // For the leaf nodes of a ModuleTree
  void markAsLeafOfTree() noexcept { m_edges.m_isLeafOfTree = 1; }
  bool isLeafOfTree() const noexcept { return m_edges.m_isLeafOfTree; }
  ChildList& children() { return ensureModule().children; }
};

// Guards the size of a leaf node, as most nodes are leaf nodes. What only modules have belongs in
// ModulePart, and what few networks need or the search does not read in a list beside the nodes, in
// ModuleTree. The lossy feature adds two doubles.
//
// Skip the guard under debug-STL configs (_GLIBCXX_DEBUG, libc++ debug,
// MSVC _ITERATOR_DEBUG_LEVEL>0): those inflate std::vector/iterator layout, so
// InfoNode legitimately exceeds these release-layout bounds without any real
// regression. The guard's job is to catch re-bloat in normal builds, not to
// constrain debug-iterator layouts.
#if !defined(_GLIBCXX_DEBUG) && !defined(_GLIBCXX_DEBUG_PEDANTIC)                            \
    && !defined(_LIBCPP_DEBUG) && !(defined(_LIBCPP_DEBUG_LEVEL) && _LIBCPP_DEBUG_LEVEL > 0) \
    && !(defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0)
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
static_assert(sizeof(InfoNode) <= 88, "InfoNode is larger than it needs to be for a leaf node (lossy build)");
#else
static_assert(sizeof(InfoNode) <= 72, "InfoNode is larger than it needs to be for a leaf node");
#endif
#endif

} // namespace infomap

#endif // INFONODE_H_
