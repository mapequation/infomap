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
#ifndef SWIG
#include "ObjectPool.h"
#endif
#include "iterators/treeIterators.h"
#include "iterators/IterWrapper.h"
#include "../utils/MetaCollection.h"
#include "../utils/SlimVector.h"

#include <stdexcept>
#include <memory>
#include <utility>
#include <ostream>
#include <vector>
#include <limits>

namespace infomap {

#ifndef SWIG
// Internal allocation plumbing; kept out of the SWIG bindings so the pool type
// does not leak into the generated wrappers.
class InfoNode;

template <typename T>
class ObjectPool;
using NodePool = ObjectPool<InfoNode>;

// Gives a node back to where it came from: the pool of a search, or the heap
struct NodeDeleter {
  void operator()(InfoNode* node) const noexcept;
};

// Owns a node that is not in a tree, together with everything below it
using NodePtr = std::unique_ptr<InfoNode, NodeDeleter>;

/**
 * The children of a node. The list owns them: they are destroyed with it.
 *
 * The links between the siblings are in the nodes, so the list takes no memory for each child,
 * and a child can be put in or taken out without a search for it.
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

  // Take one out
  NodePtr take(InfoNode& child) noexcept;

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
 * The out-edges and in-edges of a node in one block, the in-edges from the out-capacity on.
 *
 * The degrees of a node are known before its edges are added (see reserve()), so the block has no
 * slack and never moves while the edges of a level are built. The block belongs to the node, or it
 * is a part of a larger one for all leaf nodes that the search owns.
 */
class NodeEdges {
public:
  NodeEdges() noexcept : m_inCapacity(0), m_ownsBlock(0) {}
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

  InfoEdge* beginOut() const noexcept { return m_block; }
  InfoEdge* endOut() const noexcept { return m_block + m_outDegree; }
  InfoEdge* beginIn() const noexcept { return m_block + m_outCapacity; }
  InfoEdge* endIn() const noexcept { return m_block + m_outCapacity + m_inDegree; }
  unsigned int outDegree() const noexcept { return m_outDegree; }
  unsigned int inDegree() const noexcept { return m_inDegree; }

  // Make room for this many edges in total, keeping those added
  void reserve(unsigned int numOutEdges, unsigned int numInEdges);

  // Take this many edges at the front of a block that outlives this. Returns the rest of it.
  InfoEdge* useBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges) noexcept;

  // Have this many edges, for the caller to fill in
  void make(unsigned int numOutEdges, unsigned int numInEdges)
  {
    reserve(numOutEdges, numInEdges);
    m_outDegree = numOutEdges;
    m_inDegree = numInEdges;
  }

  void addOut(const InfoEdge& edge)
  {
    if (m_outDegree == m_outCapacity)
      reserve(2 * m_outCapacity + 1, m_inCapacity);
    m_block[m_outDegree++] = edge;
  }
  void addIn(const InfoEdge& edge)
  {
    if (m_inDegree == m_inCapacity)
      reserve(m_outCapacity, 2 * m_inCapacity + 1);
    m_block[m_outCapacity + m_inDegree++] = edge;
  }

private:
  InfoEdge* m_block = nullptr;
  unsigned int m_outCapacity = 0;
  unsigned int m_inCapacity : 31;
  unsigned int m_ownsBlock : 1; // In the capacity, since a flag of its own takes 8 bytes of each node
  unsigned int m_outDegree = 0;
  unsigned int m_inDegree = 0;
};

// Feature-only InfoNode fields, allocated out-of-line only when meta-data or
// regularized-multilayer flow is active. Ordinary and higher-order (state)
// networks never allocate this, so a node pays only the owning pointer.
struct InfoNodeExtras {
  std::vector<int> metaData; // Categorical value for each meta data dimension
  std::vector<LayerTeleFlowData> layerTeleFlowData; // For regularized multilayer flow
  std::unique_ptr<MetaCollection> metaCollection; // For modules; meta data only
  SlimVector<unsigned int> stateNodes; // For physically aggregated nodes
  ChildList collapsedChildren;
  InfoNode* owner = nullptr; // For the root of a sub-network, the module that it is a copy of

  InfoNodeExtras() = default;
  // A copy has neither the state nodes, the collapsed children nor the owner
  InfoNodeExtras(const InfoNodeExtras& other);
  InfoNodeExtras& operator=(const InfoNodeExtras&) = delete;
};
#endif

/**
 * A node of the module tree: the root, a module or a leaf.
 *
 * A node owns its children, and those that collapseChildren() has set aside. A NodePtr owns a node
 * that is not in a tree, so a node always has one owner: it goes from a NodePtr to its parent with
 * addChild(), and back with the functions that take it out. All pointers to other nodes that a
 * node hands out are without ownership. A node also owns its list of edges, but not its neighbours.
 *
 * Only the functions of the node change the tree. A copy of a node is not in the tree: it knows
 * the parent of the original but has no siblings, children or links.
 */
class InfoNode {
public:
  using child_iterator = ChildIterator<InfoNode*>;
  using const_child_iterator = ChildIterator<InfoNode const*>;

  using tree_iterator = TreeIterator<InfoNode*>;
  using const_tree_iterator = TreeIterator<InfoNode const*>;

  using leaf_node_iterator = LeafNodeIterator<InfoNode*>;

  using post_depth_first_iterator = PostDepthFirstIterator<InfoNode*>;

  using edge_iterator = InfoEdge*;
  using const_edge_iterator = InfoEdge const*;

  using edge_iterator_wrapper = IterWrapper<edge_iterator>;

  using infomap_iterator_wrapper = IterWrapper<tree_iterator>;
  using const_infomap_iterator_wrapper = IterWrapper<const_tree_iterator>;

  using child_iterator_wrapper = IterWrapper<child_iterator>;
  using const_child_iterator_wrapper = IterWrapper<const_child_iterator>;

public:
  // The search reads the fields up to the edges at every visit
  FlowData data;
  unsigned int index = 0; // Temporary index used in finding best module
  bool dirty = false; // Whether the search is to visit the node again
  bool dangling = false; // Whether a leaf node has no out-link in the network

private:
#ifndef SWIG
  NodeEdges m_edges;
#endif

public:
  unsigned int stateId = 0; // Unique state node id for the leaf nodes
  unsigned int physicalId = 0; // Physical id equals stateId for first order networks, otherwise can be non-unique
  unsigned int layerId = 0; // Layer id for multilayer networks

#ifndef SWIG
  static constexpr unsigned int noSubModule = 0xffffffffu;
  // The part of its module that the last coarse-tuning found a leaf node in, numbered over all
  // modules, for the recursive search
  unsigned int subModule = noSubModule;
#endif

private:
  InfoNode* m_parent = nullptr;
  InfoNode* m_previous = nullptr; // sibling
  InfoNode* m_next = nullptr; // sibling
#ifndef SWIG
  ChildList m_children;
#endif

public:
  // What the module adds to the codelength of the tree, for its own codebook
  double codelength = 0.0;

#ifndef SWIG
  // Empty except on networks with state nodes
  SlimVector<PhysData> physicalNodes;
#endif

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Lossy map equation leaf aggregates, additive over contained leaf nodes:
  // sum of p_alpha * h_alpha (share of the Markov entropy rate) and sum of plogp(p_alpha).
  double lossyEntropy = 0.0;
  double lossyFlowLogFlow = 0.0;
#endif

private:
  unsigned int m_numLeafMembers = 0;

#ifndef SWIG
  // Where the node was allocated and new nodes below it are, or null for the heap
  NodePool* m_pool = nullptr;
  // Out-of-line feature-only fields (meta data / regularized multilayer);
  // nullptr for the common case (ordinary + higher-order networks).
  std::unique_ptr<InfoNodeExtras> m_extras;
#endif

public:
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
        dirty(other.dirty),
        dangling(other.dangling),
        stateId(other.stateId),
        physicalId(other.physicalId),
        layerId(other.layerId),
        subModule(other.subModule),
        m_parent(other.m_parent),
        codelength(other.codelength),
        physicalNodes(other.physicalNodes),
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
        lossyEntropy(other.lossyEntropy),
        lossyFlowLogFlow(other.lossyFlowLogFlow),
#endif
        m_numLeafMembers(other.m_numLeafMembers),
        m_extras(other.m_extras ? std::make_unique<InfoNodeExtras>(*other.m_extras) : nullptr)
  {
  }

  InfoNode& operator=(const InfoNode&) = delete;

  // ---------------------------- Getters ----------------------------

  unsigned int getMetaData(unsigned int dimension = 0) noexcept;

#ifndef SWIG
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

  const SlimVector<unsigned int>& stateNodes() const noexcept
  {
    static const SlimVector<unsigned int> empty;
    return m_extras ? m_extras->stateNodes : empty;
  }
  InfoNode* collapsedFirstChild() const noexcept { return m_extras ? m_extras->collapsedChildren.first() : nullptr; }
  InfoNode* collapsedLastChild() const noexcept { return m_extras ? m_extras->collapsedChildren.last() : nullptr; }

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
#endif

  /**
   * Number of physical nodes in memory nodes
   */
  unsigned int numPhysicalNodes() const noexcept { return physicalNodes.size(); }

#ifndef SWIG
  // ---------------------------- Tree ----------------------------

  InfoNode* parent() const noexcept { return m_parent; }
  InfoNode* previous() const noexcept { return m_previous; } // sibling
  InfoNode* next() const noexcept { return m_next; } // sibling
  InfoNode* firstChild() const noexcept { return m_children.first(); }
  InfoNode* lastChild() const noexcept { return m_children.last(); }

  // For the root of a sub-network, the module of the parent network that it is a copy of
  InfoNode* owner() const noexcept { return m_extras ? m_extras->owner : nullptr; }
  void setOwner(InfoNode& module) { ensureExtras().owner = &module; }

  // Take new nodes below this one from the pool, and give this one back to it when it is removed
  void usePool(NodePool& pool) noexcept { m_pool = &pool; }
#endif

  // ---------------------------- Tree iterators ----------------------------

  // Default iteration on children
  child_iterator begin() noexcept { return { this }; }

  child_iterator end() noexcept { return { nullptr }; }

  const_child_iterator begin() const noexcept { return { this }; }

  const_child_iterator end() const noexcept { return { nullptr }; }

  child_iterator begin_child() noexcept { return { this }; }

  child_iterator end_child() noexcept { return { nullptr }; }

  const_child_iterator begin_child() const noexcept { return { this }; }

  const_child_iterator end_child() const noexcept { return { nullptr }; }

  child_iterator_wrapper children() noexcept { return { { this }, { nullptr } }; }

  const_child_iterator_wrapper children() const noexcept { return { { this }, { nullptr } }; }

  post_depth_first_iterator begin_post_depth_first() noexcept { return { this }; }

  leaf_node_iterator begin_leaf_nodes() noexcept { return { this }; }

  tree_iterator begin_tree(unsigned int maxClusterLevel = std::numeric_limits<unsigned int>::max()) noexcept { return { this, static_cast<int>(maxClusterLevel) }; }

  tree_iterator end_tree() noexcept { return { nullptr }; }

  const_tree_iterator begin_tree(unsigned int maxClusterLevel = std::numeric_limits<unsigned int>::max()) const noexcept { return { this, static_cast<int>(maxClusterLevel) }; }

  const_tree_iterator end_tree() const noexcept { return { nullptr }; }

  infomap_iterator_wrapper infomapTree(unsigned int maxClusterLevel = std::numeric_limits<unsigned int>::max()) noexcept { return { { this, static_cast<int>(maxClusterLevel) }, { nullptr } }; }

  const_infomap_iterator_wrapper infomapTree(unsigned int maxClusterLevel = std::numeric_limits<unsigned int>::max()) const noexcept { return { { this, static_cast<int>(maxClusterLevel) }, { nullptr } }; }

  // ---------------------------- Graph iterators ----------------------------

  edge_iterator begin_outEdge() noexcept { return m_edges.beginOut(); }

  edge_iterator end_outEdge() noexcept { return m_edges.endOut(); }

  edge_iterator begin_inEdge() noexcept { return m_edges.beginIn(); }

  edge_iterator end_inEdge() noexcept { return m_edges.endIn(); }

  edge_iterator_wrapper outEdges() noexcept { return { begin_outEdge(), end_outEdge() }; }

  edge_iterator_wrapper inEdges() noexcept { return { begin_inEdge(), end_inEdge() }; }

#ifndef SWIG
  // Ask for the parts of the node a visit in the search reads: the flow and the module index
  // at the start, and the place and number of the edges
  INFOMAP_ALWAYS_INLINE void prefetch() const noexcept
  {
    INFOMAP_PREFETCH(this);
    INFOMAP_PREFETCH(&m_edges);
    INFOMAP_PREFETCH(&physicalNodes);
  }

  // Ask for the links to the rest of the tree too
  INFOMAP_ALWAYS_INLINE void prefetchAll() const noexcept
  {
    prefetch();
    INFOMAP_PREFETCH(&m_next);
  }

  INFOMAP_ALWAYS_INLINE void prefetchEdges() noexcept { INFOMAP_PREFETCH(begin_outEdge()); }
#endif

  // ---------------------------- Capacity ----------------------------

  unsigned int childDegree() const noexcept { return m_children.size(); }

  bool isLeaf() const noexcept { return m_children.empty(); }

  // The children of a module are all leaves or all modules
  bool isLeafModule() const noexcept { return !isLeaf() && firstChild()->isLeaf(); }

  bool isRoot() const noexcept { return m_parent == nullptr; }

  unsigned int depth() const noexcept;

  unsigned int firstDepthBelow() const noexcept;

  unsigned int numLeafMembers() const noexcept { return m_numLeafMembers; }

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
   * Clear a cloned node to initial state
   */
  void initClean() noexcept;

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

  void setNumLeafNodes(unsigned int value) noexcept { m_numLeafMembers = value; }

#ifndef SWIG
  // Take over a node, as the last child. Returns it.
  InfoNode& addChild(NodePtr child) noexcept;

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
#endif

  // For the bindings, which have no NodePtr. The node takes over the child, and lets go of its
  // children without destroying them.
  void addChild(InfoNode* child) noexcept;
  void releaseChildren() noexcept { m_children.release(); }

  /**
   * If not already having a single child, replace children
   * with a single new node, assuming grandchildren.
   * @return the single child
   */
  InfoNode& replaceChildrenWithOneNode();

  /**
   * @return 1 if the node is removed, otherwise 0
   */
  unsigned int replaceWithChildren() noexcept;

#ifndef SWIG
  // Tree surgery for the search, not binding API; kept out of the SWIG wrappers.
  // Put the children of this module in its place in the parent. Not for a root or a leaf node.
  LiftedModule liftChildrenIntoParent() noexcept;

  //! Move the children of another module before this module's own. Leaves the other without children.
  void prependChildrenOf(InfoNode& module) noexcept;

  //! Move the children of another module after this module's own. Leaves the other without children.
  void appendChildrenOf(InfoNode& module) noexcept;

  //! Hand everything this node holds, and its place below its parent, over to a new node. Returns
  //! this node, on its own and empty. The edges of its neighbours still point to it.
  NodePtr moveTo(NodePtr newNode) noexcept;

  //! Make this module as a newly allocated one, except for its children and its place in the tree.
  void renew(const FlowData& flowData) noexcept;
#endif

  /**
   * @return The number of children removed
   */
  unsigned int replaceChildrenWithGrandChildren() noexcept;

  /**
   * Destroy this node, and its children unless removeChildren is set. They are then left to the
   * caller. For the bindings.
   */
  void remove(bool removeChildren) noexcept;

  /**
   * Delete active and collapsed child chains owned by this node.
   */
  void deleteChildren() noexcept;

  /**
   * Make room for this many out-edges and in-edges in total, keeping those added.
   */
  void reserveEdges(unsigned int numOutEdges, unsigned int numInEdges);

#ifndef SWIG
  // The edges of a node that has none: as the front of a block that outlives the node, of which
  // the rest is returned, or as a block of its own for the caller to fill in
  InfoEdge* useEdgeBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges) noexcept { return m_edges.useBlock(block, numOutEdges, numInEdges); }
  void makeEdges(unsigned int numOutEdges, unsigned int numInEdges) { m_edges.make(numOutEdges, numInEdges); }
#endif

  /**
   * List a link from this node to target at both ends.
   */
  void addOutEdge(InfoNode& target, double flow)
  {
    m_edges.addOut({ &target, flow });
    target.m_edges.addIn({ this, flow });
  }

private:
#ifndef SWIG
  friend struct NodeDeleter;
  friend class ChildList;
  friend class LiftedModule;

  void adoptChildren() noexcept;
#endif
};

// Guards the InfoNode shrink (feature-only fields moved out-of-line into
// InfoNodeExtras). The common case (ordinary + higher-order) pays only the
// extras pointer. The lossy feature adds two doubles inline.
// The default build has 176 B on 64-bit Linux and the lossy feature adds two doubles.
// The bounds carry a small margin so struct layout differences across platforms don't
// trip the guard, while still catching a field that belongs out-of-line.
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
static_assert(sizeof(InfoNode) <= 200, "InfoNode grew beyond the shrink target (lossy build)");
#else
static_assert(sizeof(InfoNode) <= 184, "InfoNode grew beyond the shrink target");
#endif
#endif

} // namespace infomap

#endif // INFONODE_H_
