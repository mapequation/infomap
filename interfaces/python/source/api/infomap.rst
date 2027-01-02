Infomap class
=============

.. currentmodule:: infomap

:class:`Infomap` holds a network and a configuration, and runs the search on them:

.. code-block:: python

   im = infomap.Infomap(num_trials=10, seed=42)  # 1. configure
   im.add_link(0, 1)                             # 2. build
   im.add_link(1, 2)
   result = im.run()                             # 3. search
   result.modules()                              # 4. read

:doc:`/the-infomap-class` says when to use it instead of :func:`infomap.run` and
:class:`Network`.

.. note::

   The result accessors on the instance (``get_modules``, ``modules``,
   ``codelength``, ``to_dataframe``, …) are **deprecated and leave in 3.0**. Read
   them off the :class:`Result` that ``run()`` returns. The examples of these
   members below show the old form. :doc:`/the-infomap-class` has the table of
   replacements.

Building a network
------------------

The adapters for graphs and matrices below are deprecated. Load graphs with
:func:`infomap.run` or the :class:`Network` ``from_*`` classmethods instead.
:meth:`~Infomap.read_file`, which reads a network file, is not deprecated.

.. autosummary::

   ~Infomap.read_file
   ~Infomap.add_networkx_graph
   ~Infomap.add_igraph_graph
   ~Infomap.add_scipy_sparse_matrix
   ~Infomap.from_scipy_sparse_matrix
   ~Infomap.add_edge_index
   ~Infomap.from_edge_index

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
   ~Infomap.run_with_options
   ~Infomap.from_options

Reading the partition
---------------------

All of these but :attr:`~Infomap.network` are deprecated.

.. autosummary::

   ~Infomap.get_modules
   ~Infomap.modules
   ~Infomap.get_multilevel_modules
   ~Infomap.multilevel_modules
   ~Infomap.get_nodes
   ~Infomap.nodes
   ~Infomap.physical_nodes
   ~Infomap.leaf_modules
   ~Infomap.get_tree
   ~Infomap.tree
   ~Infomap.physical_tree
   ~Infomap.get_links
   ~Infomap.links
   ~Infomap.flow_links
   ~Infomap.network
   ~Infomap.to_dataframe
   ~Infomap.get_dataframe
   ~Infomap.get_name
   ~Infomap.get_names
   ~Infomap.names
   ~Infomap.state_names
   ~Infomap.get_state_names

Solution metrics
----------------

All of these but :attr:`~Infomap.num_nodes`, :attr:`~Infomap.num_links`,
:attr:`~Infomap.num_physical_nodes` and :meth:`~Infomap.summary` are deprecated.

.. autosummary::

   ~Infomap.codelength
   ~Infomap.codelengths
   ~Infomap.index_codelength
   ~Infomap.module_codelength
   ~Infomap.meta_codelength
   ~Infomap.one_level_codelength
   ~Infomap.relative_codelength_savings
   ~Infomap.num_top_modules
   ~Infomap.num_leaf_modules
   ~Infomap.num_non_trivial_top_modules
   ~Infomap.num_levels
   ~Infomap.max_depth
   ~Infomap.num_nodes
   ~Infomap.num_links
   ~Infomap.num_physical_nodes
   ~Infomap.effective_num_top_modules
   ~Infomap.effective_num_leaf_modules
   ~Infomap.get_effective_num_modules
   ~Infomap.entropy_rate
   ~Infomap.meta_entropy
   ~Infomap.have_memory
   ~Infomap.elapsed_time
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
