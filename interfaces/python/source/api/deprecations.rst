Deprecation policy
==================

.. currentmodule:: infomap

Infomap's Python API follows a predictable deprecation contract so you can rely
on it across releases. Nothing listed here left before 3.0. The reference docs mark each deprecated name
with the release that deprecated it.

Signature tiers
---------------

Every entry point (:func:`run`, :meth:`Network.run`, :class:`Infomap` and
:meth:`Infomap.run`) has the options most runs touch as keywords of its own:
``seed``, ``num_trials``, ``two_level``, ``directed`` and ``markov_time``.

:class:`Options` carries them all, and it is the parameter reference::

    import infomap

    options = infomap.Options(regularized=True, flow_tolerance=1e-12)
    result = infomap.run("network.net", options=options)
    im = infomap.Infomap(options=options)

:func:`run` and :meth:`Network.run` also take any other engine option as a
keyword, for a one-off. :class:`Infomap` and :meth:`Infomap.run` did so up to
2.x. From 3.0 they raise a :class:`TypeError` that has the call to write
instead, with the values given. Some options have another replacement:

- Files are written with the ``Result.write_*`` and ``Network.write_*`` methods,
  not with ``no_file_output``, ``tree``, ``clu``, ``out_name``, ….
- The engine log goes through :mod:`logging`, not ``silent`` and
  ``verbosity_level`` (see :doc:`/working-with-infomap/running-and-options`).
- ``num_threads`` replaces ``threads``.
- ``print_config_fingerprint`` is a CLI-only diagnostic with no library
  replacement.
- ``pretty`` had no effect.

Flags are named
---------------

From 3.0 a flag has to be passed by name:
``result.write_tree("out.tree", states=True)``, not
``result.write_tree("out.tree", True)``. The writers, ``read_file``, the graph
adapters on :class:`Infomap`, and :func:`infomap.merge.merge_trial_results` took
them by position before. ``to_dataframe(index=)`` takes a column name only: leave
it out, instead of passing ``False``, to keep the default index.

Redesigned result access
-------------------------

The readers on :class:`Infomap` (``get_modules``, ``codelength``,
``num_top_modules``, and friends) were deprecated in 2.15 and left in 3.0. The
immutable :class:`Result` that :func:`run` and :meth:`Infomap.run` return has
them all. Read scalars as properties (``result.codelength``) and collections as
methods (``result.modules()``, ``result.nodes()``, ``result.tree()``). A removed
name raises an :class:`AttributeError` that says what to write instead. See
:doc:`/working-with-infomap/results-and-iteration`.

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
and the older ``depth_level`` keep working as aliases through 2.x and emit the
legacy tier's :class:`DeprecationWarning`; they leave in 3.0. On the same
grounds :attr:`Result.max_depth` is a deprecated alias of
:attr:`Result.num_levels`.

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
  :func:`find_communities` and :func:`find_igraph_communities`. The old
  spellings keep working, emit the legacy tier's :class:`DeprecationWarning`,
  and leave in 3.0.
- ``annotate_networkx_graph`` and ``annotate_igraph_graph`` are the pre-2.16
  spellings of :func:`infomap.io.export.annotate_networkx` and
  :func:`infomap.io.export.annotate_igraph` -- the ``_graph`` suffix that
  ``to_networkx`` / ``from_networkx`` never carried. Same arguments; the long
  names emit the legacy tier's :class:`DeprecationWarning` and leave in 3.0.
- ``include_self_links`` is a deprecated alias kept for backward compatibility.
  Infomap includes self-links by default. Pass ``no_self_links=True`` to
  exclude them. Passing ``include_self_links`` explicitly emits a
  :class:`FutureWarning` -- the louder tier, shown under every filter, because
  an argument you actually typed is being ignored.

Error base classes
------------------

:class:`infomap.merge.MergeError` derives from :class:`InfomapError` since 2.16,
so ``except InfomapError`` catches shard-merge failures too; it derived from
plain ``Exception`` before. ``except MergeError`` keeps working.

Through 2.x, :class:`InfomapError` inherits :class:`RuntimeError`, and
:class:`NotRunError` also keeps :class:`ValueError` in its MRO. Pre-taxonomy
``except RuntimeError`` / ``except ValueError`` code therefore keeps working.
These legacy bases detach in 3.0 — catch :class:`InfomapError` (or a subclass)
instead. See :doc:`errors`.
