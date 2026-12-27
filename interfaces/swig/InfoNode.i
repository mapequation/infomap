%module infomap

%{
/* Includes the header in the wrapper code */
#include "src/core/InfoNode.h"
%}

%include "FlowData.i"
%include "InfoEdge.i"
%include "std_string.i"
%include "std_vector.i"

namespace std {
    %template(vector_uint) std::vector<unsigned int>;
}

#ifdef SWIGPYTHON
%feature("docstring") infomap::InfoNode
"A node in the hierarchical partition tree.

The underlying node type of the tree-walking iterators on :class:`Infomap`
(:meth:`Infomap.tree`, :meth:`Infomap.nodes`, and friends); the iterators
proxy its attributes and expose it directly via their ``current()`` method.
Exposes the node's ids, flow, and position in the tree as properties.";
#endif

/* Parse the header file to generate wrappers */
%include "src/core/InfoNode.h"

// The ids of the state nodes that a leaf of the physical iterators stands for, empty on
// other nodes. The engine keeps them in a type of its own, which is not wrapped, so they
// are read as a copy.
%naturalvar infomap::InfoNode::stateNodes;
%extend infomap::InfoNode
{
    const std::vector<unsigned int> stateNodes;

    // The place in the tree, which only the engine changes
    %immutable;
    infomap::InfoNode* owner;
    infomap::InfoNode* parent;
    infomap::InfoNode* previous;
    infomap::InfoNode* next;
    infomap::InfoNode* firstChild;
    infomap::InfoNode* lastChild;
    %mutable;

    // A node has no Infomap of its own. These are kept for the programs that call them.
    unsigned int infomapChildDegree() const { return $self->childDegree(); }
    bool disposeInfomap() { return false; }
    infomap::InfoNode* getInfomapRoot() { return nullptr; }
    const infomap::InfoNode* getInfomapRoot() const { return nullptr; }
    infomap::InfomapBase& getInfomap() { throw std::logic_error("InfoNode::getInfomap() called but infomap is null"); }
    const infomap::InfomapBase& getInfomap() const { throw std::logic_error("InfoNode::getInfomap() called but infomap is null"); }
}

%{
static const std::vector<unsigned int>& infomap_InfoNode_stateNodes_get(infomap::InfoNode* node)
{
    // Outlives the call: the wrapper converts the ids after it returns.
    static thread_local std::vector<unsigned int> ids;
    ids.assign(node->stateNodes().begin(), node->stateNodes().end());
    return ids;
}

static infomap::InfoNode& infomap_current(infomap::InfoNode* node) { return *node; }

// The getters of the place in the tree, also for the iterators, with the attributes of their node
#define INFOMAP_TREE_GETTER(TYPE, LINK) \
    static infomap::InfoNode* infomap_##TYPE##_##LINK##_get(infomap::TYPE* self) { return infomap_current(self).LINK(); }
#define INFOMAP_TREE_GETTERS(TYPE)         \
    INFOMAP_TREE_GETTER(TYPE, owner)       \
    INFOMAP_TREE_GETTER(TYPE, parent)      \
    INFOMAP_TREE_GETTER(TYPE, previous)    \
    INFOMAP_TREE_GETTER(TYPE, next)        \
    INFOMAP_TREE_GETTER(TYPE, firstChild)  \
    INFOMAP_TREE_GETTER(TYPE, lastChild)

INFOMAP_TREE_GETTERS(InfoNode)
%}

#ifdef SWIGPYTHON
%extend infomap::InfoNode
{
	%insert("python") %{

		@property
		def node_id(self):
			"""Get the physical node id.

			Returns
			-------
			int
				The node id
			"""
			return self.physicalId

		@property
		def state_id(self):
			"""Get the state id of the node.

			Returns
			-------
			int
				The state id
			"""
			return self.stateId

		@property
		def flow(self):
			"""Get the flow of the node.

			Returns
			-------
			float
				The flow
			"""
			return self.data.flow

		@property
		def layer_id(self):
			"""Get the layer id of a multilayer node.

			Returns
			-------
			int
				The layer id
			"""
			return self.layerId

		@property
		def child_degree(self):
			"""The number of children.

			Returns
			-------
			int
				Number of children
			"""
			return self.childDegree()

		@property
		def is_leaf(self):
			"""True if the node has no children.

			Returns
			-------
			bool
				Is leaf node
			"""
			return self.isLeaf()

		@property
		def is_leaf_module(self):
			"""True if the node has children but no grandchildren.

			Returns
			-------
			bool
				Is leaf module
			"""
			return self.isLeafModule()

		@property
		def is_root(self):
			"""True if the node has no parent.

			Returns
			-------
			bool
				Is root
			"""
			return self.isRoot()

		@property
		def meta_data(self):
			"""Meta data (on first dimension if more).

			Returns
			-------
			int
				The meta data
			"""
			return self.getMetaData()

		def get_meta_data(self, dimension = 0):
			"""Get meta data on a specific dimension.

			Parameters
			----------
			dimension : int
				The dimension (default 0)

			Returns
			-------
			int
				The meta data
			"""
			return self.getMetaData(dimension)
	%}
}
#endif
