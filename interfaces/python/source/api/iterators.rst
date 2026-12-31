Tree nodes and iterators
========================

.. currentmodule:: infomap

Walking a partition yields nodes via these iterator types. :meth:`Result.tree`
and :meth:`Result.leaf_modules` return them (the legacy :meth:`Infomap.tree` and
friends return the same objects). Each step yields an iterator positioned at the
current node. The iterator proxies the attributes of the underlying
:class:`InfoNode` (available via ``current()``).

.. autoclass:: InfoNode
   :members:

State-node iterators
--------------------

.. autoclass:: InfomapIterator
   :members:

.. autoclass:: InfomapLeafModuleIterator
   :members:
   :inherited-members:

.. autoclass:: InfomapLeafIterator
   :members:
   :inherited-members:

Physical-node iterators
-----------------------

.. autoclass:: InfomapIteratorPhysical
   :members:
   :inherited-members:

.. autoclass:: InfomapLeafIteratorPhysical
   :members:
   :inherited-members:
