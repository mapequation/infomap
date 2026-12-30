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
#include "../utils/Range.h"

#include <stdexcept>
#include <memory>
#include <utility>
#include <ostream>
#include <vector>

namespace infomap {

// Internal allocation plumbing
class InfoNode;
class ModuleNode;

template <typename T>
class ObjectPool;
using ModulePool = ObjectPool<ModuleNode>;

// Gives a node back to where it came from: a module to its pool or the heap, and a leaf node to the
// heap. The leaf nodes of a ModuleTree stay, as the tree destroys those together.
struct NodeDeleter {
  void operator()(InfoNode* node) const noexcept;
};

// Owns a node that is not in a tree, together with everything below it
using NodePtr = std::unique_ptr<InfoNode, NodeDeleter>;
using ModulePtr = std::unique_ptr<ModuleNode, NodeDeleter>;

/**
 * The children of a module. The list owns them: they are destroyed with it.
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
  ModulePtr replace(ModuleNode& child, ChildList&& children) noexcept;
  ChildList putBack(ModulePtr child, InfoNode* first, InfoNode* last, unsigned int numChildren) noexcept;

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
  LiftedModule(ModulePtr module, InfoNode* firstChild, InfoNode* lastChild, unsigned int numChildren) noexcept;

  // Take the children back, and put the module where it was
  void restore() noexcept;

private:
  ModulePtr m_module;
  InfoNode* m_firstChild;
  InfoNode* m_lastChild;
  unsigned int m_numChildren;
};

using EdgeRange = Range<const InfoEdge*>;

/**
 * The out-edges and in-edges of a node in one block, the out-edges first.
 *
 * The numbers of edges are known before the edges are, so the block has no slack. It belongs to the
 * node, or it is a part of a larger one for all leaf nodes of a tree. Trees of the same network can
 * share that one, so only a block of its own can be changed after it is filled in.
 */
class NodeEdges {
public:
  NodeEdges() noexcept : m_inDegree(0), m_ownsBlock(0) {}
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
  InfoEdge* useBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges) noexcept;

  // Read the edges of another node, which outlive this
  void share(const NodeEdges& other) noexcept { useBlock(other.m_block, other.m_outDegree, other.m_inDegree); }

  // Have this many edges in a block of its own, for the caller to fill in
  void make(unsigned int numOutEdges, unsigned int numInEdges);

  // One edge more, which takes a new block. Only for a few edges.
  void addOut(const InfoEdge& edge);
  void addIn(const InfoEdge& edge);

private:
  InfoEdge* m_block = nullptr;
  unsigned int m_outDegree = 0;
  unsigned int m_inDegree : 31;
  unsigned int m_ownsBlock : 1;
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

// The part of it that is allocated out-of-line, only when meta-data or regularized-multilayer flow
// is active. Ordinary and higher-order (state) networks never allocate this, so a node pays only
// the owning pointer.
struct ObjectiveExtras {
  std::vector<int> metaData; // Categorical value for each meta data dimension
  std::vector<LayerTeleFlowData> layerTeleFlowData; // For regularized multilayer flow
  std::unique_ptr<MetaCollection> metaCollection; // For modules; meta data only

  ObjectiveExtras() = default;
  ObjectiveExtras(const ObjectiveExtras& other);
  ObjectiveExtras& operator=(const ObjectiveExtras& other) { return *this = ObjectiveExtras(other); }
  ObjectiveExtras(ObjectiveExtras&&) noexcept = default;
  ObjectiveExtras& operator=(ObjectiveExtras&&) noexcept = default;
  ~ObjectiveExtras() = default;

  bool empty() const noexcept { return metaData.empty() && layerTeleFlowData.empty() && metaCollection == nullptr; }
};

// All that a node has out-of-line
struct InfoNodeExtras : ObjectiveExtras {
  std::vector<unsigned int> stateNodes; // For physically aggregated nodes
  ChildList collapsedChildren; // For modules
  ModuleNode* owner = nullptr; // For the root of a sub-network, the module that it is a copy of

  InfoNodeExtras() = default;
  // A copy has neither the state nodes, the collapsed children nor the owner
  InfoNodeExtras(const InfoNodeExtras& other) : ObjectiveExtras(other) {}
  InfoNodeExtras& operator=(const InfoNodeExtras&) = delete;
};

/**
 * A node of the module tree. This type is that of the leaf nodes, which are most of the nodes.
 * The root and the modules are of the type ModuleNode.
 *
 * All pointers to other nodes that a node hands out are without ownership. A node owns its list of
 * edges, but not its neighbours. What can be asked of any node is here, and what changes the tree
 * is in ModuleNode.
 *
 * A copy of a node is a leaf node that is not in the tree: it knows the parent of the original but
 * has no siblings or links. So the copy of a module is one node that stands for the module, as in the
 * search for super modules.
 */
class InfoNode {
public:
  using child_iterator = ChildIterator<InfoNode*>;
  using const_child_iterator = ChildIterator<const InfoNode*>;

  // The search reads the fields up to the edges at every visit
  FlowData data;
  unsigned int index = 0; // Temporary index used in finding best module
  unsigned int number = 0; // Its place in the network that its edges are part of. They know it by this.

private:
  NodeEdges m_edges;

public:
  unsigned int stateId = 0; // Unique state node id for the leaf nodes
  unsigned int physicalId = 0; // Physical id equals stateId for first order networks, otherwise can be non-unique
  unsigned int layerId = 0; // Layer id for multilayer networks

  static constexpr unsigned int noSubModule = 0xffffffffu;
  // The part of its module that the last coarse-tuning found a leaf node in, numbered over all
  // modules, for the recursive search
  unsigned int subModule = noSubModule;

private:
  ModuleNode* m_parent = nullptr;
  InfoNode* m_next = nullptr; // sibling

  std::unique_ptr<InfoNodeExtras> m_extras;

public:
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  ObjectiveData objectiveData;
#endif

private:
  static constexpr unsigned int noPhysicalNode = 0xffffffffu;
  // The physical node of a leaf node, with all its flow. A module has a list instead.
  unsigned int m_physicalNode = noPhysicalNode;
  bool m_isModule = false; // Whether this is a ModuleNode
  bool m_isInLeafStore = false; // Whether a ModuleTree owns the memory, for its leaf nodes

public:
  bool dangling = false; // Whether a leaf node has no out-link in the network

  InfoNode(const FlowData& flowData)
      : data(flowData) {}

  // For first order nodes, physicalId equals stateId
  InfoNode(const FlowData& flowData, unsigned int stateId)
      : data(flowData), stateId(stateId), physicalId(stateId) {}

  InfoNode(const FlowData& flowData, unsigned int stateId, unsigned int physicalId)
      : data(flowData), stateId(stateId), physicalId(physicalId) {}

  InfoNode(const FlowData& flowData, unsigned int stateId, unsigned int physicalId, unsigned int layerId)
      : data(flowData), stateId(stateId), physicalId(physicalId), layerId(layerId) {}

  InfoNode() = default;

  InfoNode(const InfoNode& other)
      : data(other.data),
        index(other.index),
        number(other.number),
        stateId(other.stateId),
        physicalId(other.physicalId),
        layerId(other.layerId),
        subModule(other.subModule),
        m_parent(other.m_parent),
        m_extras(other.m_extras ? std::make_unique<InfoNodeExtras>(*other.m_extras) : nullptr),
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
        objectiveData(other.objectiveData),
#endif
        m_physicalNode(other.m_physicalNode),
        dangling(other.dangling)
  {
  }

  InfoNode& operator=(const InfoNode&) = delete;

  // ---------------------------- Module or leaf node ----------------------------

  // Whether it can have children
  bool isModule() const noexcept { return m_isModule; }

  // This node as the module it is. Throws if it is a leaf node.
  ModuleNode& asModule();
  const ModuleNode& asModule() const;

  // ---------------------------- Getters ----------------------------

  unsigned int getMetaData(unsigned int dimension = 0) noexcept;

  // ---------------------------- Out-of-line extras ----------------------------
  static const std::vector<int>& emptyMetaData() noexcept
  {
    static const std::vector<int> empty;
    return empty;
  }
  static const std::vector<LayerTeleFlowData>& emptyLayerTeleFlowData() noexcept
  {
    static const std::vector<LayerTeleFlowData> empty;
    return empty;
  }

  const std::vector<int>& metaData() const noexcept { return m_extras ? m_extras->metaData : emptyMetaData(); }
  const std::vector<LayerTeleFlowData>& layerTeleFlowData() const noexcept { return m_extras ? m_extras->layerTeleFlowData : emptyLayerTeleFlowData(); }

  const std::vector<unsigned int>& stateNodes() const noexcept
  {
    static const std::vector<unsigned int> empty;
    return m_extras ? m_extras->stateNodes : empty;
  }

  InfoNodeExtras& ensureExtras()
  {
    if (!m_extras)
      m_extras = std::make_unique<InfoNodeExtras>();
    return *m_extras;
  }

  // ---------------------------- Meta collection ----------------------------
  // Allocated only for nodes that carry meta data, via the extras struct.
  bool hasMetaCollection() const noexcept { return m_extras && m_extras->metaCollection != nullptr; }
  MetaCollection& metaCollection() noexcept { return *m_extras->metaCollection; } // precondition: hasMetaCollection()
  const MetaCollection& metaCollection() const noexcept { return *m_extras->metaCollection; }
  const MetaCollection* metaCollectionPtr() const noexcept { return m_extras ? m_extras->metaCollection.get() : nullptr; }

  MetaCollection& ensureMetaCollection()
  {
    auto& extras = ensureExtras();
    if (!extras.metaCollection)
      extras.metaCollection = std::make_unique<MetaCollection>();
    return *extras.metaCollection;
  }

  // ---------------------------- Physical nodes ----------------------------
  // On networks with state nodes: the physical nodes of the state nodes within, with their flow

  unsigned int numPhysicalNodes() const noexcept;

  template <typename Function>
  void forEachPhysicalNode(Function&& use) const;

  template <typename Function>
  void renumberPhysicalNodes(Function&& newIndex);

  // All flow of the node is in one physical node, as that of a leaf node is
  void setPhysicalNode(unsigned int physicalIndex);
  void clearPhysicalNodes() noexcept;

  // Ask for the list of a module
  void prefetchPhysicalNodes() const noexcept;

  // ---------------------------- Tree ----------------------------

  ModuleNode* parent() const noexcept { return m_parent; }
  InfoNode* previous() const noexcept; // sibling. Only a module knows it, and a leaf node looks for itself.
  InfoNode* next() const noexcept { return m_next; } // sibling
  InfoNode* firstChild() const noexcept;
  InfoNode* lastChild() const noexcept;

  // For the root of a sub-network, the module of the parent network that it is a copy of
  ModuleNode* owner() const noexcept { return m_extras ? m_extras->owner : nullptr; }

  // ---------------------------- Ranges ----------------------------
  // For range-based for loops and the standard algorithms

  // A node is the range of its children
  child_iterator begin() noexcept { return { this }; }
  child_iterator end() noexcept { return {}; }
  const_child_iterator begin() const noexcept { return { this }; }
  const_child_iterator end() const noexcept { return {}; }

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

  // Ask for the links to the rest of the tree too
  INFOMAP_ALWAYS_INLINE void prefetchAll() const noexcept
  {
    prefetch();
    INFOMAP_PREFETCH(&m_next);
  }

  INFOMAP_ALWAYS_INLINE void prefetchEdges() noexcept { INFOMAP_PREFETCH(m_edges.out().begin()); }

  // ---------------------------- Capacity ----------------------------

  unsigned int childDegree() const noexcept;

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
  bool isFirst() const noexcept;

  bool isLast() const noexcept;

  unsigned int childIndex() const noexcept;

  // Generate 1-based tree path
  std::vector<unsigned int> calculatePath() const noexcept;

  unsigned int id() const noexcept { return stateId; }

  // ---------------------------- Operators ----------------------------

  bool operator==(const InfoNode& rhs) const noexcept { return this == &rhs; }

  bool operator!=(const InfoNode& rhs) const noexcept { return this != &rhs; }

  friend std::ostream& operator<<(std::ostream& out, const InfoNode& node) noexcept
  {
    if (node.isLeaf())
      out << "[" << node.physicalId << "]";
    else
      out << "[module]";
    return out;
  }

  // ---------------------------- Mutators ----------------------------

  /**
   * Take some nodes from their parents, given as a list of all children of those. Going through the
   * list is much faster than following the children from sibling to sibling through memory. They
   * still know the parent they had.
   */
  static std::vector<NodePtr> takeFromParents(const std::vector<InfoNode*>& children);

  /**
   * Forget the parent and siblings, for a node that they have let go of. They are not told.
   */
  void forgetPlace() noexcept;

  // The edges of a node that has none: as the front of a block that outlives the node, of which
  // the rest is returned, or as a block of its own for the caller to fill in
  InfoEdge* useEdgeBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges) noexcept { return m_edges.useBlock(block, numOutEdges, numInEdges); }
  void makeEdges(unsigned int numOutEdges, unsigned int numInEdges) { m_edges.make(numOutEdges, numInEdges); }
  Range<InfoEdge*> ownOutEdges() { return m_edges.ownOut(); }
  Range<InfoEdge*> ownInEdges() { return m_edges.ownIn(); }

  // Read the edges of another node, which outlive this one
  void shareEdgesOf(const InfoNode& other) noexcept { m_edges.share(other.m_edges); }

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
  friend class LeafStore;
  friend class LiftedModule;
  friend class ModuleNode;

  const ModuleNode& self() const noexcept; // precondition: isModule()
  ModuleNode& self() noexcept;
};

/**
 * The root of the tree or a module, which are the nodes that can have children.
 *
 * A module owns its children, and those that collapseChildren() has set aside. A NodePtr owns a node
 * that is not in a tree, so a node always has one owner: it goes from a NodePtr to its parent with
 * addChild(), and back with the functions that take it out.
 *
 * Only the functions of this class change the tree.
 */
class ModuleNode : public InfoNode {
public:
  ModuleNode() { m_isModule = true; }
  explicit ModuleNode(const FlowData& flowData, unsigned int stateId = 0) : InfoNode(flowData, stateId) { m_isModule = true; }

  ModuleNode(const ModuleNode&) = delete;
  ModuleNode& operator=(const ModuleNode&) = delete;

  // What the module adds to the codelength of the tree, for its own codebook
  double codelength = 0.0;

  // Take what the objective keeps of another module. A module of a sub-search gives it to the one
  // that is made from it in the main tree, where the objective reads it to price the module.
  void copyObjectiveData(const ModuleNode& other);

  void addPhysicalNode(unsigned int physicalIndex, double flow) { m_physicalNodes.emplace_back(physicalIndex, flow); }

  void setOwner(ModuleNode& module) { ensureExtras().owner = &module; }

  // Take new modules below this one from the pool, and give this one back to it when it is removed
  void usePool(ModulePool& pool) noexcept { m_pool = &pool; }

  InfoNode* collapsedFirstChild() const noexcept { return m_extras ? m_extras->collapsedChildren.first() : nullptr; }
  InfoNode* collapsedLastChild() const noexcept { return m_extras ? m_extras->collapsedChildren.last() : nullptr; }

  // ---------------------------- Ranges ----------------------------

  // The children, where they are modules. Throws at one that is a leaf node.
  Range<ChildModuleIterator<ModuleNode*>> childModules() noexcept { return { { this }, {} }; }
  Range<ChildModuleIterator<const ModuleNode*>> childModules() const noexcept { return { { this }, {} }; }

  // This module and those below it, each before the modules within it
  Range<ModuleIterator<ModuleNode*>> modules() noexcept { return { { this }, {} }; }
  Range<ModuleIterator<const ModuleNode*>> modules() const noexcept { return { { this }, {} }; }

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
  InfoNode& addChild(NodePtr child) noexcept;
  ModuleNode& addChild(ModulePtr child) noexcept;

  // Take out all children, in their order
  std::vector<NodePtr> takeChildren();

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
  ModuleNode& replaceChildrenWithOneNode();

  /**
   * @return 1 if the node is removed, otherwise 0
   */
  unsigned int replaceWithChildren() noexcept;

  // Tree surgery for the search
  // Put the children of this module in its place in the parent. Not for a root or one without children.
  LiftedModule liftChildrenIntoParent() noexcept;

  //! Move the children of another module before this module's own. Leaves the other without children.
  void prependChildrenOf(ModuleNode& module) noexcept;

  //! Move the children of another module after this module's own. Leaves the other without children.
  void appendChildrenOf(ModuleNode& module) noexcept;

  //! Hand everything this module holds, and its place below its parent, over to a new one. Returns
  //! this module, on its own and empty. The edges of its neighbours still point to it.
  ModulePtr moveTo(ModulePtr newModule) noexcept;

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

private:
  friend class InfoNode;
  friend class ChildList;
  friend struct NodeDeleter;
  friend class LiftedModule;

  void adoptChildren() noexcept;

  InfoNode* m_previous = nullptr; // sibling, for the module to be replaced by its children
  ChildList m_children;
  std::vector<PhysData> m_physicalNodes; // Empty except on networks with state nodes
  ModulePool* m_pool = nullptr; // Where the module was allocated and new ones below it are, or null for the heap
};

inline const ModuleNode& InfoNode::self() const noexcept { return static_cast<const ModuleNode&>(*this); }
inline ModuleNode& InfoNode::self() noexcept { return static_cast<ModuleNode&>(*this); }

inline ModuleNode& InfoNode::asModule()
{
  if (!m_isModule)
    throw std::logic_error("InfoNode::asModule() called on a leaf node");
  return self();
}

inline const ModuleNode& InfoNode::asModule() const { return const_cast<InfoNode*>(this)->asModule(); }

inline InfoNode* InfoNode::firstChild() const noexcept { return m_isModule ? self().m_children.first() : nullptr; }
inline InfoNode* InfoNode::lastChild() const noexcept { return m_isModule ? self().m_children.last() : nullptr; }
inline unsigned int InfoNode::childDegree() const noexcept { return m_isModule ? self().m_children.size() : 0; }

inline bool InfoNode::isFirst() const noexcept { return !m_parent || m_parent->firstChild() == this; }
inline bool InfoNode::isLast() const noexcept { return !m_parent || m_parent->lastChild() == this; }

inline unsigned int InfoNode::numPhysicalNodes() const noexcept
{
  return m_isModule ? static_cast<unsigned int>(self().m_physicalNodes.size()) : m_physicalNode != noPhysicalNode;
}

template <typename Function>
INFOMAP_ALWAYS_INLINE void InfoNode::forEachPhysicalNode(Function&& use) const
{
  if (!m_isModule) {
    if (m_physicalNode != noPhysicalNode)
      use(PhysData(m_physicalNode, data.flow));
    return;
  }
  for (const PhysData& physicalNode : self().m_physicalNodes)
    use(physicalNode);
}

template <typename Function>
void InfoNode::renumberPhysicalNodes(Function&& newIndex)
{
  if (!m_isModule) {
    if (m_physicalNode != noPhysicalNode)
      m_physicalNode = newIndex(m_physicalNode);
    return;
  }
  for (PhysData& physicalNode : self().m_physicalNodes)
    physicalNode.physNodeIndex = newIndex(physicalNode.physNodeIndex);
}

inline void InfoNode::setPhysicalNode(unsigned int physicalIndex)
{
  if (m_isModule)
    self().m_physicalNodes.assign(1, PhysData(physicalIndex, data.flow));
  else
    m_physicalNode = physicalIndex;
}

inline void InfoNode::clearPhysicalNodes() noexcept
{
  if (m_isModule)
    self().m_physicalNodes.clear();
  else
    m_physicalNode = noPhysicalNode;
}

INFOMAP_ALWAYS_INLINE inline void InfoNode::prefetchPhysicalNodes() const noexcept
{
  if (m_isModule)
    INFOMAP_PREFETCH(&self().m_physicalNodes);
}

// Guards the size of a leaf node, as most nodes are leaf nodes. What only modules have belongs in
// ModuleNode, and what few networks need in InfoNodeExtras. The lossy feature adds two doubles.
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
static_assert(sizeof(InfoNode) <= 128, "InfoNode is larger than it needs to be for a leaf node (lossy build)");
#else
static_assert(sizeof(InfoNode) <= 112, "InfoNode is larger than it needs to be for a leaf node");
#endif
#endif

} // namespace infomap

#endif // INFONODE_H_
