%module infomap

%{
/* Includes the header in the wrapper code */
#include "src/core/iterators/InfomapIterator.h"
%}

%include "std_deque.i"

namespace std {
    %template(deque_uint) std::deque<unsigned int>;
}

%include "InfoNode.i"

#ifdef SWIGPYTHON
%feature("docstring") infomap::InfomapIterator
"Depth-first pre-order iterator over the full partition tree, modules and
leaf nodes alike. Returned by :meth:`Infomap.tree`. Each step exposes the
current node's attributes (``module_id``, ``path``, ``depth``, ``flow``, ...)
directly on the iterator.";

%feature("docstring") infomap::InfomapModuleIterator
"Depth-first iterator over the module nodes of the partition tree, skipping
leaf nodes.";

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

%feature("docstring") infomap::InfomapParentIterator
"Iterator that walks upward from a node, parent by parent, until the root.";
#endif

/* Parse the header file to generate wrappers */
%include "src/core/iterators/InfomapIterator.h"

// The iterators have the attributes of their current node, and SWIG calls a getter of
// their own for the one that InfoNode.i adds.
%{
static const std::vector<unsigned int>& infomap_InfomapIterator_stateNodes_get(infomap::InfomapIterator* it)
{
    return infomap_InfoNode_stateNodes_get(it->current());
}

static const std::vector<unsigned int>& infomap_InfomapParentIterator_stateNodes_get(infomap::InfomapParentIterator* it)
{
    return infomap_InfoNode_stateNodes_get(it->current());
}
%}


#ifdef SWIGPYTHON
%extend infomap::InfomapIterator
{

    // Make the class iterable, and wait until
    // first call to next() to yield first element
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


        @property
        def module_id(self):
            """Get the module id of the node.

            Returns
            -------
            int
                The module id
            """
            return self.moduleId()

        _path = path
        @property
        def path(self):
            """Get the path to the node in the tree.

            Returns
            -------
            tuple of ints
                The path
            """
            return self._path()

        _depth = depth
        @property
        def depth(self):
            """Get the depth.

            Returns
            -------
            int
                The depth
            """
            return self._depth()

        @property
        def modular_centrality(self):
            """Get the modular centrality of the node.

            Returns
            -------
            float
                The modular centrality
            """
            return self.modularCentrality()

        @property
        def child_index(self):
            """Get the child index.

            Returns
            -------
            int
                The child index
            """
            return self.childIndex()

        # Forward to the node it currently points to
        def __getattr__(self, name):
            return getattr(self.current(), name)

    %}
}



%extend infomap::InfomapLeafModuleIterator
{

    // Make the class iterable, and wait until
    // first call to next() to yield first element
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

        @property
        def module_id(self):
            """Get the module id of the node.

            Returns
            -------
            int
                The module id
            """
            return self.moduleId()

        _path = path
        @property
        def path(self):
            """Get the path to the node in the tree.

            Returns
            -------
            tuple of ints
                The path
            """
            return self._path()

        _depth = depth
        @property
        def depth(self):
            """Get the depth.

            Returns
            -------
            int
                The depth
            """
            return self._depth()

        @property
        def modular_centrality(self):
            """Get the modular centrality of the node.

            Returns
            -------
            float
                The modular centrality
            """
            return self.modularCentrality()

        @property
        def child_index(self):
            """Get the child index.

            Returns
            -------
            int
                The child index
            """
            return self.childIndex()

        # Forward to the node it currently points to
        def __getattr__(self, name):
            return getattr(self.current(), name)

    %}
}



%extend infomap::InfomapLeafIterator
{

    // Make the class iterable, and wait until
    // first call to next() to yield first element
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


        @property
        def module_id(self):
            """Get the module id of the node.

            Returns
            -------
            int
                The module id
            """
            return self.moduleId()

        _path = path
        @property
        def path(self):
            """Get the path to the node in the tree.

            Returns
            -------
            tuple of ints
                The path
            """
            return self._path()

        _depth = depth
        @property
        def depth(self):
            """Get the depth.

            Returns
            -------
            int
                The depth
            """
            return self._depth()

        @property
        def modular_centrality(self):
            """Get the modular centrality of the node.

            Returns
            -------
            float
                The modular centrality
            """
            return self.modularCentrality()

        @property
        def child_index(self):
            """Get the child index.

            Returns
            -------
            int
                The child index
            """
            return self.childIndex()

        # Forward to the node it currently points to
        def __getattr__(self, name):
            return getattr(self.current(), name)

    %}
}



%extend infomap::InfomapIteratorPhysical
{

    // Make the class iterable, and wait until
    // first call to next() to yield first element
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


        @property
        def module_id(self):
            """Get the module id of the node.

            Returns
            -------
            int
                The module id
            """
            return self.moduleId()

        _path = path
        @property
        def path(self):
            """Get the path to the node in the tree.

            Returns
            -------
            tuple of ints
                The path
            """
            return self._path()

        _depth = depth
        @property
        def depth(self):
            """Get the depth.

            Returns
            -------
            int
                The depth
            """
            return self._depth()

        @property
        def modular_centrality(self):
            """Get the modular centrality of the node.

            Returns
            -------
            float
                The modular centrality
            """
            return self.modularCentrality()

        @property
        def child_index(self):
            """Get the child index.

            Returns
            -------
            int
                The child index
            """
            return self.childIndex()

        # Forward to the node it currently points to
        def __getattr__(self, name):
            return getattr(self.current(), name)

    %}
}



%extend infomap::InfomapLeafIteratorPhysical
{

    // Make the class iterable, and wait until
    // first call to next() to yield first element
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


        @property
        def module_id(self):
            """Get the module id of the node.

            Returns
            -------
            int
                The module id
            """
            return self.moduleId()

        _path = path
        @property
        def path(self):
            """Get the path to the node in the tree.

            Returns
            -------
            tuple of ints
                The path
            """
            return self._path()

        _depth = depth
        @property
        def depth(self):
            """Get the depth.

            Returns
            -------
            int
                The depth
            """
            return self._depth()

        @property
        def modular_centrality(self):
            """Get the modular centrality of the node.

            Returns
            -------
            float
                The modular centrality
            """
            return self.modularCentrality()

        @property
        def child_index(self):
            """Get the child index.

            Returns
            -------
            int
                The child index
            """
            return self.childIndex()

        # Forward to the node it currently points to
        def __getattr__(self, name):
            return getattr(self.current(), name)

    %}
}
#endif