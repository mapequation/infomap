Quick start
===========

This page shows the smallest useful calls: run Infomap on a graph and read the
result. For worked examples with plotting, dataframe inspection, and export,
see :doc:`working-with-infomap/index`.

Run on a graph
--------------

:func:`infomap.run` accepts a network and returns an immutable
:class:`~infomap.Result`:

.. code-block:: python

    import networkx as nx
    import infomap

    graph = nx.karate_club_graph()
    result = infomap.run(graph, seed=123, num_trials=20)

    print(result.num_top_modules)   # e.g. 3
    print(result.codelength)        # e.g. ~4.09 bits per step
    print(result.modules())         # {node_id: module_id}

The input can be a NetworkX or igraph graph, a SciPy sparse matrix, a ``(2, E)``
edge index, a network file path, an iterable of ``(u, v[, w])`` links, or a
:class:`~infomap.Network`. The common options ``seed``, ``num_trials``,
``two_level``, ``directed``, and ``markov_time`` are keyword arguments. Every
other engine option works as a keyword too, or in an :class:`~infomap.Options`
(see `Reusable configuration`_).

Without any graph library installed, the bundled example networks in
:mod:`infomap.datasets` work directly:

.. code-block:: python

    result = infomap.run(infomap.datasets.two_triangles())

Build a network step by step
-----------------------------

To add nodes and links yourself, use a :class:`~infomap.Network`:

.. code-block:: python

    from infomap import Network, run

    net = Network()
    net.add_link(0, 1)
    net.add_link(1, 2)
    net.add_link(2, 0)
    result = run(net)

    print(result.codelength)

The ``from_*`` constructors take the adapter options that :func:`infomap.run`
does not, such as a different edge-weight attribute or explicit directedness:

.. code-block:: python

    from infomap import Network, run

    net = Network.from_networkx(graph, weight="capacity")
    result = run(net, num_trials=20)

Reusable configuration
----------------------

Keep a configuration in an :class:`~infomap.Options` and use it in many runs. A
keyword argument replaces the value in the options:

.. code-block:: python

    from infomap import Options, run

    options = Options(num_trials=20, regularized=True)
    result = run(graph, options=options, seed=123)

Read the result
---------------

The numbers of a :class:`~infomap.Result` are properties, and what slices or
converts the partition is a method:

.. code-block:: python

    result.codelength            # float, bits per step
    result.num_top_modules       # int
    result.num_levels            # depth of the hierarchy

    result.modules()             # {node_id: module_id} at the top level
    result.modules(level=2)      # one level deeper
    for node in result.nodes():  # per-node views
        node.node_id, node.module_id, node.flow

    result.to_dataframe(["node_id", "module_id", "flow"])
    result.write_clu("out.clu")  # or write_tree, write_flow_tree, ...

``to_dataframe`` and ``to_series`` need pandas:
``pip install "infomap[pandas]"``.

Explore interactively
---------------------

The ``infomap-shell`` command opens a Python shell with Infomap imported and
ready; see :doc:`installation` for details.

The stateful Infomap class
--------------------------

Code that builds an :class:`infomap.Infomap`, calls ``add_*``, and then ``run()``
keeps working. :doc:`the-infomap-class` says when to use it, and how to move to
the functions above.

Good to know
------------

The :doc:`FAQ <faq>` has more on each:

- **Output options write nothing.** ``Options(tree=True)`` has no effect in
  Python. Write from the ``Result``, or from the ``Network`` (``write_pajek``).
- **A matrix or edge index is not a graph.** ``infomap.run(A, directed=True)``
  raises; build it with ``Network.from_scipy_sparse_matrix(A, directed=True)``.
  Convert a dense matrix with ``scipy.sparse.csr_matrix(A)`` first.
- **Result keys are node ids, not graph labels.** When the labels are strings,
  tuples, or floats, Infomap gives the nodes ids of its own. Ask for your labels
  with ``result.modules(labels=True)``.

Next steps
----------

- :doc:`concepts/index` explains *why* Infomap finds the communities it does:
  flow, the map equation, and hierarchy.
- :doc:`working-with-infomap/index` covers every input format, the options worth
  tuning, and how to read, visualise, and export results.
- :doc:`flow-models/index` covers richer networks: memory, multilayer, temporal,
  metadata, and bipartite.
