Deprecation policy
==================

.. currentmodule:: infomap

Nothing listed here leaves before 3.0. Until then the old spelling keeps working.
The reference marks each deprecated name with the release that deprecated it.

Most deprecated names emit a :class:`DeprecationWarning`. Python shows it by default
when the calling code runs as a script (``__main__``, per PEP 565), and elsewhere with
``python -W``. The text below says where it is another warning.

Signature tiers
---------------

The keyword arguments on :class:`Infomap` and :meth:`Infomap.run` are split into
two tiers:

- **Common tier** — the handful of options most runs touch (``seed``,
  ``num_trials``, ``two_level``, ``directed``, ``markov_time``). These stay on
  the :class:`Infomap` signatures.
- **Advanced tier** — all other options. They are deprecated on the
  :class:`Infomap` signatures since 2.15 and leave those signatures in 3.0. Most
  stay available through :class:`Options`::

      import infomap

      options = infomap.Options(regularized=True, flow_tolerance=1e-12)
      result = infomap.run("network.net", options=options)

  :func:`run` and :meth:`Network.run` also take these options as keywords, and
  that is not deprecated. A few options have another replacement:

  - The file-output options (``no_file_output``, ``tree``, ``clu``,
    ``out_name``, …) move to the ``Result.write_*`` / ``Network.write_*``
    methods.
  - ``silent`` and ``verbosity_level`` give way to logging (see
    :doc:`/working-with-infomap/running-and-options`).
  - ``num_threads`` replaces ``threads``.
  - ``print_config_fingerprint`` is a CLI-only diagnostic with no library
    replacement.

Redesigned result access
-------------------------

The result accessors on :class:`Infomap` (``get_modules``, ``codelength``,
``num_top_modules``, and the others) are deprecated since 2.15. Read them off the
:class:`Result` that :func:`run` and :meth:`Infomap.run` return.
:doc:`/the-infomap-class` has the table of replacements.

The tree-level selector
-----------------------

From 2.16 the :class:`Result` readers and ``write_clu`` select a level of the
hierarchy with ``level`` (``1`` is the top, coarsest level; ``-1`` the bottom)::

    result.modules(level=2)
    result.to_dataframe(level=-1)
    result.write_clu("bottom.clu", level=-1)

``depth`` was the selector through 2.15, but the same word is
:attr:`TreeNode.depth`, a node's distance from the root, so
``result.nodes(depth=1)`` yielded nodes whose ``.depth`` is ``2``. ``depth``
and the older ``depth_level`` are deprecated aliases. So is
:attr:`Result.max_depth`, of :attr:`Result.num_levels`.

Compatibility aliases
---------------------

- On the graph constructors and finders, ``node_id`` and ``layer_id`` were
  the *attribute names* to read ids from, while ``node_ids`` on the matrix
  constructors was a *sequence of labels* -- two unrelated parameters that read
  as singular and plural of one. From 2.16 the attribute names are
  ``node_id_attribute`` / ``layer_id_attribute`` (the ``*_attribute`` spelling
  ``meta_attribute`` already uses) and the label sequence is ``node_labels``,
  on :meth:`Network.from_networkx`, :meth:`Network.from_igraph`,
  :meth:`Network.from_scipy_sparse_matrix`, :meth:`Network.from_edge_index`,
  :func:`find_communities` and :func:`find_igraph_communities`.
- ``annotate_networkx_graph`` and ``annotate_igraph_graph`` are the pre-2.16
  spellings of :func:`infomap.io.export.annotate_networkx` and
  :func:`infomap.io.export.annotate_igraph`, with the same arguments.
- ``include_self_links`` is an old option. Infomap includes self-links by default,
  and ``no_self_links=True`` excludes them. ``pretty`` has no effect. Passing either
  one emits a :class:`FutureWarning`, which Python always shows.

Error base classes
------------------

:class:`infomap.merge.MergeError` derives from :class:`InfomapError` since 2.16,
so ``except InfomapError`` catches it too. :doc:`errors` says which built-in
exceptions the errors also derive from until 3.0.
