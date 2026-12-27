Infomap class
=============

.. currentmodule:: infomap

:class:`Infomap` is the stateful entry point for the whole workflow: build a
network, run the search, then read the partition back. Its remaining strength is
building a network incrementally, one link at a time:

.. code-block:: python

   im = infomap.Infomap(num_trials=10, seed=42)  # 1. configure
   im.add_link(0, 1)                             # 2. build incrementally
   im.add_link(1, 2)
   result = im.run()                             # 3. search
   result.modules()                              # 4. read

Everything else on this page refines one of those four steps. The tables below
group the members by purpose; the full reference, with signatures and
docstrings, follows underneath.

.. note::

   ``run()`` returns a :class:`Result`, and every metric and module is read from
   it. The readers that the class itself had in 2.x (``im.get_modules()``,
   ``im.codelength``, …) are gone: each raises an ``AttributeError`` that names
   its replacement. See :doc:`/the-infomap-class` for the table. For one-shot
   use, prefer :func:`infomap.run`. The stateful class remains the way to build
   incrementally and to write the native output files.

Building a network
------------------

The graph-library and matrix adapters below are deprecated. Load graphs with
:func:`infomap.run` or the :class:`Network` ``from_*`` classmethods instead (see
the note above). Only :meth:`~Infomap.read_file`, which reads a native network
file, is current.

.. autosummary::

   ~Infomap.read_file
   ~Infomap.add_networkx_graph
   ~Infomap.add_igraph_graph
   ~Infomap.add_scipy_sparse_matrix
   ~Infomap.add_edge_index

**Links and nodes directly:**

.. autosummary::

   ~Infomap.add_link
   ~Infomap.add_links
   ~Infomap.add_node
   ~Infomap.add_nodes
   ~Infomap.remove_link
   ~Infomap.remove_links

**Multilayer and state-node inputs:**

.. autosummary::

   ~Infomap.add_state_node
   ~Infomap.add_state_nodes
   ~Infomap.add_multilayer_intra_link
   ~Infomap.add_multilayer_intra_links
   ~Infomap.add_multilayer_inter_link
   ~Infomap.add_multilayer_inter_links
   ~Infomap.add_multilayer_link
   ~Infomap.add_multilayer_links

**Names, metadata, and setup:**

.. autosummary::

   ~Infomap.set_name
   ~Infomap.set_names
   ~Infomap.set_meta_data
   ~Infomap.bipartite_start_id
   ~Infomap.initial_partition

Running Infomap
---------------

.. autosummary::

   ~Infomap.run
   ~Infomap.options

Reading the network and the last run
------------------------------------

.. autosummary::

   ~Infomap.network
   ~Infomap.num_nodes
   ~Infomap.num_links
   ~Infomap.num_physical_nodes
   ~Infomap.summary

Writing output
--------------

.. autosummary::

   ~Infomap.write
   ~Infomap.write_clu
   ~Infomap.write_tree
   ~Infomap.write_flow_tree
   ~Infomap.write_state_network
   ~Infomap.write_json
   ~Infomap.write_newick
   ~Infomap.write_pajek
   ~Infomap.write_csv

Full reference
--------------

.. autoclass:: Infomap
   :members:
   :inherited-members:
