// The nodes of the partition tree and the iterators over them, as Python hands them out:
// the documented API (source/api/iterators.rst), and only for reading.

%{
#include "src/core/InfoNode.h"
#include "src/core/iterators/InfomapIterator.h"
%}

%include "attribute.i"

%nodefaultctor;
%nodefaultdtor infomap::FlowData;
%nodefaultdtor infomap::InfoNode;

%immutable;

%rename(enter_flow) infomap::FlowData::enterFlow;
%rename(exit_flow) infomap::FlowData::exitFlow;
%rename(teleport_flow) infomap::FlowData::teleportFlow;
%rename(teleport_weight) infomap::FlowData::teleportWeight;
%feature("docstring") infomap::FlowData "The flow of a node, as its ``data``.";
%feature("docstring") infomap::FlowData::flow "The flow of the node.";
%feature("docstring") infomap::FlowData::enterFlow "The flow entering the node.";
%feature("docstring") infomap::FlowData::exitFlow "The flow exiting the node.";

%rename(node_id) infomap::InfoNode::physicalId;
%rename(state_id) infomap::InfoNode::stateId;
%rename(layer_id) infomap::InfoNode::layerId;
%rename(get_meta_data) infomap::InfoNode::getMetaData;

%feature("docstring") infomap::InfoNode
"A node in the hierarchical partition tree.

The underlying node type of the tree-walking iterators on :class:`Infomap`
(:meth:`Infomap.tree`, :meth:`Infomap.nodes`, and friends); the iterators
proxy its attributes and expose it directly via their ``current()`` method.
Exposes the node's ids, flow, and position in the tree as properties.";
%feature("docstring") infomap::InfoNode::physicalId "The physical node id.";
%feature("docstring") infomap::InfoNode::stateId "The state id of the node.";
%feature("docstring") infomap::InfoNode::layerId "The layer id of a multilayer node.";
%feature("docstring") infomap::InfoNode::flow "The flow of the node.";
%feature("docstring") infomap::InfoNode::child_degree "The number of children.";
%feature("docstring") infomap::InfoNode::is_leaf "True if the node has no children.";
%feature("docstring") infomap::InfoNode::is_leaf_module "True if the node has children but no grandchildren.";
%feature("docstring") infomap::InfoNode::is_root "True if the node has no parent.";
%feature("docstring") infomap::InfoNode::meta_data "Meta data (on first dimension if more).";
%feature("docstring") infomap::InfoNode::getMetaData
"Get meta data on a specific dimension.

Parameters
----------
dimension : int
    The dimension (default 0)

Returns
-------
int
    The meta data";

%feature("docstring") infomap::InfoNode::state_nodes
"The ids of the state nodes that a leaf of :meth:`Infomap.physical_tree` stands
for, a tuple of ints. Empty on other nodes.";
%naturalvar infomap::InfoNode::state_nodes;
%{
static const std::vector<unsigned int>& infomap_InfoNode_state_nodes_get(infomap::InfoNode* node) { return node->stateNodes(); }
%}

%attribute_custom(infomap::InfoNode, double, flow, flow, flow, self_->data.flow, self_->data.flow);
%attribute(infomap::InfoNode, unsigned int, child_degree, childDegree);
%attribute(infomap::InfoNode, bool, is_leaf, isLeaf);
%attribute(infomap::InfoNode, bool, is_leaf_module, isLeafModule);
%attribute(infomap::InfoNode, bool, is_root, isRoot);
%attribute(infomap::InfoNode, unsigned int, meta_data, getMetaData);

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
%}

namespace infomap {

struct FlowData {
  double flow;
  double enterFlow;
  double exitFlow;
  double teleportFlow;
  double teleportWeight;
};

class InfoNode {
public:
  FlowData data;
  unsigned int stateId;
  unsigned int physicalId;
  unsigned int layerId;

  unsigned int getMetaData(unsigned int dimension = 0);

  %extend { const std::vector<unsigned int> state_nodes; }
};

struct InfomapIterator {
  InfoNode* current();
  void stepForward();
  bool isEnd() const;
  InfomapIterator copy() const;

  // The first call to next() yields the element that the iterator starts at
  %insert("python") %{
        def __iter__(self):
            self._firstYielded = False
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

struct InfomapLeafModuleIterator : public InfomapIterator {};
struct InfomapLeafIterator : public InfomapIterator {};
struct InfomapIteratorPhysical : public InfomapIterator {};
struct InfomapLeafIteratorPhysical : public InfomapIteratorPhysical {};

} // namespace infomap

%mutable;
%clearnodefaultctor;
