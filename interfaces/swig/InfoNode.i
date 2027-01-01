// The nodes of the partition tree and the iterators over them, as Python hands them out:
// the documented API (source/api/iterators.rst), and only for reading.

%{
#include "src/core/ResultNode.h"
#include "src/core/iterators/InfomapIterator.h"
%}

%include "attribute.i"

%nodefaultctor;

%immutable;

%rename(enter_flow) infomap::FlowData::enterFlow;
%rename(exit_flow) infomap::FlowData::exitFlow;
%rename(teleport_flow) infomap::FlowData::teleportFlow;
%rename(teleport_weight) infomap::FlowData::teleportWeight;
%feature("docstring") infomap::FlowData "The flow of a node, as its ``data``.";
%feature("docstring") infomap::FlowData::flow "The flow of the node.";
%feature("docstring") infomap::FlowData::enterFlow "The flow entering the node.";
%feature("docstring") infomap::FlowData::exitFlow "The flow exiting the node.";

// A node is a copy of what the tree has of it, which Python then owns, and so is its flow. So both
// stay as they are when the tree changes or goes away.
%rename(InfoNode) infomap::ResultNode;
%newobject infomap::InfomapIterator::current;
%newobject infomap::ResultNode::data;
%{
#define infomap_ResultNode_data_get(node) new infomap::FlowData((node)->data)
%}

%rename(node_id) infomap::ResultNode::physicalId;
%rename(state_id) infomap::ResultNode::stateId;
%rename(layer_id) infomap::ResultNode::layerId;
%rename(get_meta_data) infomap::ResultNode::getMetaData;

%feature("docstring") infomap::ResultNode
"A node in the hierarchical partition tree.

The underlying node type of the tree-walking iterators on :class:`Infomap`
(:meth:`Infomap.tree`, :meth:`Infomap.nodes`, and friends); the iterators
proxy its attributes and expose it directly via their ``current()`` method.
Exposes the node's ids, flow, and position in the tree as properties.";
%feature("docstring") infomap::ResultNode::physicalId "The physical node id.";
%feature("docstring") infomap::ResultNode::stateId "The state id of the node.";
%feature("docstring") infomap::ResultNode::layerId "The layer id of a multilayer node.";
%feature("docstring") infomap::ResultNode::flow "The flow of the node.";
%feature("docstring") infomap::ResultNode::child_degree "The number of children.";
%feature("docstring") infomap::ResultNode::is_leaf "True if the node has no children.";
%feature("docstring") infomap::ResultNode::is_leaf_module "True if the node has children but no grandchildren.";
%feature("docstring") infomap::ResultNode::is_root "True if the node has no parent.";
%feature("docstring") infomap::ResultNode::meta_data "Meta data (on first dimension if more).";
%feature("docstring") infomap::ResultNode::getMetaData
"Get meta data on a specific dimension.

Parameters
----------
dimension : int
    The dimension (default 0)

Returns
-------
int
    The meta data";

%feature("docstring") infomap::ResultNode::state_nodes
"The ids of the state nodes that a leaf of :meth:`Infomap.physical_tree` stands
for, a tuple of ints. Empty on other nodes.";
%naturalvar infomap::ResultNode::state_nodes;
%{
static const std::vector<unsigned int>& infomap_ResultNode_state_nodes_get(infomap::ResultNode* node) { return node->stateNodes(); }
%}

%attribute_custom(infomap::ResultNode, double, flow, flow, flow, self_->data.flow, self_->data.flow);
%attribute(infomap::ResultNode, unsigned int, child_degree, childDegree);
%attribute(infomap::ResultNode, bool, is_leaf, isLeaf);
%attribute(infomap::ResultNode, bool, is_leaf_module, isLeafModule);
%attribute(infomap::ResultNode, bool, is_root, isRoot);
%attribute(infomap::ResultNode, unsigned int, meta_data, getMetaData);

%feature("docstring") infomap::InfomapIterator
"Depth-first pre-order iterator over the full partition tree, modules and
leaf nodes alike. Returned by :meth:`Infomap.tree`. Each step exposes the
current node's attributes (``module_id``, ``path``, ``depth``, ``flow``, ...)
directly on the iterator.";
%feature("docstring") infomap::InfomapIterator::module_id "The module id of the node.";
%feature("docstring") infomap::InfomapIterator::path "The path to the node in the tree, a tuple of ints.";
%feature("docstring") infomap::InfomapIterator::depth "The depth of the node in the tree.";
%feature("docstring") infomap::InfomapIterator::child_index "The child index of the node.";
%feature("docstring") infomap::InfomapIterator::modular_centrality "The modular centrality of the node.";

%feature("docstring") infomap::InfomapLeafModuleIterator
"Iterator over the leaf modules of the partition tree (modules whose children
are leaf nodes). Returned by :meth:`Infomap.leaf_modules`.";

%feature("docstring") infomap::InfomapLeafIterator
"Iterator over the leaf nodes of the partition tree. Returned by
:meth:`Infomap.nodes`.";

%feature("docstring") infomap::InfomapIteratorPhysical
"Like :class:`InfomapIterator`, but aggregates state nodes belonging to the
same physical node within each leaf module. Returned by
:meth:`Infomap.physical_tree` for memory networks.";

%feature("docstring") infomap::InfomapLeafIteratorPhysical
"Iterator over the leaf nodes of the partition tree, aggregating state nodes
belonging to the same physical node within each leaf module.";

%attribute(infomap::InfomapIterator, unsigned int, module_id, moduleId);
%attribute(infomap::InfomapIterator, unsigned int, depth, depth);
%attribute(infomap::InfomapIterator, unsigned int, child_index, childIndex);
%attribute(infomap::InfomapIterator, double, modular_centrality, modularCentrality);
%naturalvar infomap::InfomapIterator::path;
%extend infomap::InfomapIterator { const std::vector<unsigned int> path; }
%{
static const std::vector<unsigned int>& infomap_InfomapIterator_path_get(infomap::InfomapIterator* it) { return it->path(); }

// It stays at the end, which C++ does not check
template <typename Iterator>
void infomapStepForward(Iterator& it)
{
  if (!it.isEnd())
    ++it;
}
%}

namespace infomap {

struct FlowData {
  double flow;
  double enterFlow;
  double exitFlow;
  double teleportFlow;
  double teleportWeight;
};

class ResultNode {
public:
  unsigned int stateId;
  unsigned int physicalId;
  unsigned int layerId;

  unsigned int getMetaData(unsigned int dimension = 0) const;

  %extend {
    FlowData data;
    const std::vector<unsigned int> state_nodes;
  }
};

struct InfomapIterator {
  %extend {
    // None at the end
    ResultNode* current() { return $self->isEnd() ? nullptr : new infomap::ResultNode(*$self->current()); }
    void stepForward() { infomapStepForward(*$self); }
    // The position alone, for a node that is handed out
    InfomapIterator copy() const { return *$self; }
  }
  bool isEnd() const;

  // The first call to next() yields the element that the iterator starts at
  %insert("python") %{
        _firstYielded = False

        def __iter__(self):
            return self

        def __next__(self):
            if not self._firstYielded:
                self._firstYielded = True
            else:
                self.stepForward()

            if self.isEnd():
                raise StopIteration

            return self.copy()

        # Forward to the node it currently points to
        def __getattr__(self, name):
            return getattr(self.current(), name)
  %}
};

// In C++ the type of an iterator says which nodes it goes over, so each has a step of its own
struct InfomapLeafModuleIterator : public InfomapIterator {
  %extend { void stepForward() { infomapStepForward(*$self); } }
};
struct InfomapLeafIterator : public InfomapIterator {
  %extend { void stepForward() { infomapStepForward(*$self); } }
};
struct InfomapIteratorPhysical : public InfomapIterator {
  %extend { void stepForward() { infomapStepForward(*$self); } }
};
struct InfomapLeafIteratorPhysical : public InfomapIteratorPhysical {
  %extend { void stepForward() { infomapStepForward(*$self); } }
};

} // namespace infomap

%mutable;
%clearnodefaultctor;
