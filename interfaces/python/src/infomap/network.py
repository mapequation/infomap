"""First-class network input builder.

:class:`Network` holds the engine's network
(:class:`infomap._core.NetworkInput`), without an engine around it. The methods
that add to it are in :mod:`infomap._builder`, which :class:`infomap.Infomap` has
too. Here are the constructors from graph libraries, and the run.

Every run makes an engine of its own, which the :class:`~infomap.Result` then
has. :class:`infomap.Infomap` is a :class:`Network` with options, and runs it.
"""

from __future__ import annotations

import os
from typing import TYPE_CHECKING, Any

from ._builder import _NetworkBuilder
from ._core import (
    Core,
    NetworkInput,
    apply_initial_partition,
)
from ._logging import engine_log_options as _engine_log_options
from ._logging import engine_log_routing as _engine_log_routing
from ._options import _join_args, _merge_options, _not_replaced, _render_args
from ._renamed import renamed_keyword as _renamed_keyword
from ._run import _UNSET
from .errors import _translate_engine_errors
from .io.writers import _NetworkWritersMixin

if TYPE_CHECKING:
    from collections.abc import Mapping

    import igraph  # pyright: ignore[reportMissingImports]  # optional dep, no stubs
    import networkx

    from ._options import Options
    from .result import Result


class Network(_NetworkBuilder, _NetworkWritersMixin):
    """A first-class Infomap network input builder.

    Build a network with the fluent ``add_*``/``set_*`` verbs (each returns
    ``self``), then run it via :meth:`run` or the functional :func:`infomap.run`.
    Both return an immutable :class:`~infomap.Result`.

    ``Network`` is an in-memory builder: it runs silently and does not write
    output files (its engine is created with ``--silent --no-file-output``, and
    that cannot be turned off per run). Read results off the returned
    :class:`~infomap.Result`. If you need Infomap to write ``.tree``/``.clu``
    output files, use :class:`~infomap.Infomap` instead.

    Examples
    --------
    Build a small network and run it directly:

    >>> from infomap import Network
    >>> net = (
    ...     Network()
    ...     .add_link(1, 2)
    ...     .add_link(1, 3)
    ...     .add_link(2, 3)
    ...     .add_link(3, 4)
    ...     .add_link(4, 5)
    ...     .add_link(4, 6)
    ...     .add_link(5, 6)
    ... )
    >>> result = net.run()
    >>> result.num_top_modules
    2
    >>> for node_id, module_id in sorted(result.modules().items()):
    ...     print(node_id, module_id)
    1 1
    2 1
    3 1
    4 2
    5 2
    6 2

    A :class:`Network` can also be handed to :func:`infomap.run`:

    >>> from infomap import run
    >>> result = run(net)
    >>> result.num_top_modules
    2
    """

    #: ``{internal_id: label}`` mapping populated by the graph-library
    #: constructors (``from_networkx``/``from_igraph``/``from_scipy_sparse_matrix``/
    #: ``from_edge_index``). Empty on a manually built or file-loaded ``Network``,
    #: mirroring :class:`~infomap.Infomap`, so the attribute is always present.
    node_id_to_label: dict[int, Any]

    def __init__(self) -> None:
        self._set_up("--no-file-output", {})

    @classmethod
    def _with_options(cls, args: str | None, given: dict[str, Any]) -> Network:
        """A network whose engines all have these arguments and options."""
        net = cls.__new__(cls)
        net._set_up(args, given)
        return net

    def _set_up(self, args: str | None, given: dict[str, Any]) -> None:
        self._args = args
        self._given = {"silent": True, **given}
        log_options = _engine_log_options(given.get("verbosity_level", 1))
        self._input = NetworkInput(
            _join_args(args, _render_args({**self._given, **log_options}))
        )
        # Always present so attribute access never raises; the graph-library
        # constructors replace it with the id->label mapping they build.
        self.node_id_to_label = {}
        # The engine and the Result of the latest run
        self._latest_core: Core | None = None
        self._result: Result | None = None

    def _new_core(
        self, args: str | None = None, given: Mapping[str, Any] | None = None
    ) -> Core:
        """An engine with the options of this network, and after them a run's.

        The one place where options from different sources meet. An option is
        written where it was given last, and the engine lets the last value apply
        to what is in ``args``.
        """
        given = dict(given or {})
        verbosity_level = {**self._given, **given}.get("verbosity_level", 1)
        # A call each time, as logging can be configured between two runs
        given.update(_engine_log_options(verbosity_level))
        return Core(
            _join_args(
                _render_args(self._input.option_defaults),
                self._args,
                _render_args(_not_replaced(self._given, given)),
                args,
                _render_args(given),
            ),
            self._input,
        )

    @property
    def _core(self) -> Core:
        """The engine of the latest run, or one that has not run."""
        if self._latest_core is None:
            self._latest_core = self._new_core()
        return self._latest_core

    def _writer_core(self) -> Core:
        return self._core

    def _run(
        self,
        args: str | None,
        options: Options,
        given: Mapping[str, Any],
        initial_partition,
        labels,
    ) -> Result:
        """One run, on an engine of its own. For :class:`Infomap` too."""
        from ._run import _warn_links_not_left_out
        from .result import Result

        _warn_links_not_left_out(options, self._input)
        # Frees the previous tree first, unless the caller still has its Result
        self._result = self._latest_core = None
        core = self._new_core(args, given)
        if initial_partition:
            apply_initial_partition(core, initial_partition)
        # classify=True: the engine reads auxiliary input (cluster_data,
        # meta_data) at run time, so input failures surfacing here become
        # NetworkParseError; everything else is InfomapError.
        with _engine_log_routing(), _translate_engine_errors(classify=True):
            core.run("")
        self._result, self._latest_core = Result(core, labels), core
        return self._result

    def __repr__(self) -> str:
        return f"Network(num_nodes={self.num_nodes}, num_links={self.num_links})"

    # ----------------------------------------
    # Constructors from graph libraries
    # ----------------------------------------

    @classmethod
    def from_file(
        cls, path: str | os.PathLike[str], *, accumulate: bool = True
    ) -> Network:
        """Build a :class:`Network` by reading a network file.

        Parameters
        ----------
        path : str or os.PathLike
            Path to an Infomap-readable network file.
        accumulate : bool, optional
            Accumulate onto already added nodes and links. Default ``True``.
        """
        net = cls()
        net.read_file(path, accumulate=accumulate)
        return net

    @classmethod
    def from_networkx(
        cls,
        g: networkx.Graph,
        *,
        weight: str | None = "weight",
        node_id_attribute: str = "node_id",
        layer_id_attribute: str = "layer_id",
        multilayer_inter_intra_format: bool = True,
        meta_attribute: str | None = None,
        node_id: str | None = _UNSET,
        layer_id: str | None = _UNSET,
    ) -> Network:
        """Build a :class:`Network` from a NetworkX graph.

        Loads ``g`` via the same adapter :meth:`Infomap.add_networkx_graph`
        uses. The ``{internal_id: label}`` mapping is stored on
        :attr:`node_id_to_label`. Pass ``meta_attribute`` to use a node
        attribute as Infomap metadata (values are encoded to integers, so
        string categories work).

        ``node_id_attribute`` names the node attribute holding the physical
        node id (implying a state network) and ``layer_id_attribute`` the one
        holding the layer id (implying a multilayer network) -- the
        ``*_attribute`` spelling ``meta_attribute`` already uses.

        .. deprecated:: 2.16
            ``node_id`` and ``layer_id`` are the pre-2.16 spellings of
            ``node_id_attribute`` and ``layer_id_attribute``; they emit a
            :class:`DeprecationWarning` and leave in 3.0. (``node_id`` read as
            the singular of ``node_ids``, a different parameter.)

        The ``weight`` parameter -- the edge-data key to read, or ``None`` to
        treat every edge as unit weight -- matches networkx's own ``weight``
        argument. Each sibling constructor names its weight parameter after its
        own source library, so the spelling differs by design:
        :meth:`from_igraph` ``edge_weights`` / ``vertex_weights``,
        :meth:`from_scipy_sparse_matrix` ``weighted``, :meth:`from_edge_index`
        ``edge_weight``.

        An edge without the ``weight`` key gets weight 1. When no edge has it
        but the edges carry other numeric data -- a graph built with
        ``nx.from_pandas_edgelist(df, edge_attr="passengers")``, say -- a
        :class:`UserWarning` names those keys, because the run would otherwise
        be unweighted without a sign. Name the key to use it, or pass
        ``weight=None`` to run unweighted on purpose.
        """
        from .io.networkx import add_networkx_graph as _add_networkx_graph

        node_id_attribute = _renamed_keyword(
            "Network.from_networkx",
            new_name="node_id_attribute",
            new_value=node_id_attribute,
            old_name="node_id",
            old_value=node_id,
            default="node_id",
        )
        layer_id_attribute = _renamed_keyword(
            "Network.from_networkx",
            new_name="layer_id_attribute",
            new_value=layer_id_attribute,
            old_name="layer_id",
            old_value=layer_id,
            default="layer_id",
        )
        net = cls()
        net.node_id_to_label = _add_networkx_graph(
            net,
            g,
            weight=weight,
            node_id=node_id_attribute,
            layer_id=layer_id_attribute,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )
        return net

    @classmethod
    def from_igraph(
        cls,
        g: igraph.Graph,
        *,
        edge_weights: Any = None,
        vertex_weights: Any = None,
        node_id_attribute: str = "node_id",
        layer_id_attribute: str = "layer_id",
        multilayer_inter_intra_format: bool = True,
        meta_attribute: str | None = None,
        node_id: str | None = _UNSET,
        layer_id: str | None = _UNSET,
    ) -> Network:
        """Build a :class:`Network` from a python-igraph graph.

        Loads ``g`` via the same adapter :meth:`Infomap.add_igraph_graph` uses.
        The ``{internal_id: label}`` mapping is stored on
        :attr:`node_id_to_label`. Pass ``meta_attribute`` to use a vertex
        attribute as Infomap metadata (values are encoded to integers, so
        string categories work).

        ``node_id_attribute`` names the vertex attribute holding the physical
        node id (implying a state network) and ``layer_id_attribute`` the one
        holding the layer id (implying a multilayer network).

        .. deprecated:: 2.16
            ``node_id`` and ``layer_id`` are the pre-2.16 spellings of
            ``node_id_attribute`` and ``layer_id_attribute``; they emit a
            :class:`DeprecationWarning` and leave in 3.0.

        The ``edge_weights`` / ``vertex_weights`` parameters match
        python-igraph's own ``Graph.community_infomap(edge_weights,
        vertex_weights)`` names. Each sibling constructor names its weight
        parameter after its own source library, so the spelling differs by
        design: :meth:`from_networkx` ``weight``,
        :meth:`from_scipy_sparse_matrix` ``weighted``, :meth:`from_edge_index`
        ``edge_weight``.

        With ``edge_weights=None`` a ``"weight"`` edge attribute is read when
        the graph has one, and every edge gets weight 1 otherwise. In that
        case a :class:`UserWarning` names any other numeric edge attributes,
        because the run would otherwise be unweighted without a sign; name the
        attribute to use it.
        """
        from .io.igraph import add_igraph_graph as _add_igraph_graph

        node_id_attribute = _renamed_keyword(
            "Network.from_igraph",
            new_name="node_id_attribute",
            new_value=node_id_attribute,
            old_name="node_id",
            old_value=node_id,
            default="node_id",
        )
        layer_id_attribute = _renamed_keyword(
            "Network.from_igraph",
            new_name="layer_id_attribute",
            new_value=layer_id_attribute,
            old_name="layer_id",
            old_value=layer_id,
            default="layer_id",
        )
        net = cls()
        net.node_id_to_label = _add_igraph_graph(
            net,
            g,
            edge_weights=edge_weights,
            vertex_weights=vertex_weights,
            node_id=node_id_attribute,
            layer_id=layer_id_attribute,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )
        return net

    @classmethod
    def from_scipy_sparse_matrix(
        cls,
        A: Any,
        *,
        directed: bool = False,
        weighted: bool = True,
        node_labels: Any = None,
        node_ids: Any = _UNSET,
    ) -> Network:
        """Build a :class:`Network` from a SciPy sparse adjacency matrix.

        Loads ``A`` via the same adapter
        :meth:`Infomap.add_scipy_sparse_matrix` uses. The
        ``{internal_id: label}`` mapping is stored on
        :attr:`node_id_to_label`.

        ``node_labels`` gives the matrix rows external labels, one per row;
        without it the row indices are the node ids.

        .. deprecated:: 2.16
            ``node_ids`` is the pre-2.16 spelling of ``node_labels``; it emits a
            :class:`DeprecationWarning` and leaves in 3.0. (It read as the
            plural of ``node_id`` on the graph constructors, which names an
            attribute rather than a sequence.)

        ``directed`` defaults to ``False``: a symmetric adjacency is the common
        undirected case, so ``A[i, j]`` and ``A[j, i]`` are folded together.
        This per-format default differs across the constructors --
        :meth:`from_networkx` and :meth:`from_igraph` infer directedness from
        the graph, while :meth:`from_edge_index` defaults to ``directed=True``.

        ``weighted`` -- use the matrix values as weights, else treat every
        nonzero entry as weight 1 -- is a local name: ``scipy.sparse.csgraph``
        has no such flag. Each sibling constructor names its weight parameter
        after its own source library, so the spelling differs by design:
        :meth:`from_networkx` ``weight``, :meth:`from_igraph` ``edge_weights`` /
        ``vertex_weights``, :meth:`from_edge_index` ``edge_weight``.
        """
        from .io.scipy import add_scipy_sparse_matrix as _add_scipy_sparse_matrix

        node_labels = _renamed_keyword(
            "Network.from_scipy_sparse_matrix",
            new_name="node_labels",
            new_value=node_labels,
            old_name="node_ids",
            old_value=node_ids,
            default=None,
        )
        net = cls()
        net.node_id_to_label = _add_scipy_sparse_matrix(
            net,
            A,
            directed=directed,
            weighted=weighted,
            node_ids=node_labels,
            labels_parameter="node_labels",
        )
        return net

    @classmethod
    def from_edge_index(
        cls,
        edge_index: Any,
        *,
        edge_weight: Any = None,
        num_nodes: int | None = None,
        directed: bool = _UNSET,
        node_labels: Any = None,
        node_ids: Any = _UNSET,
    ) -> Network:
        """Build a :class:`Network` from a PyG-style edge index.

        Loads ``edge_index`` via the same adapter
        :meth:`Infomap.add_edge_index` uses. The ``{internal_id: label}``
        mapping is stored on :attr:`node_id_to_label`.

        ``node_labels`` gives the nodes external labels, one per node index;
        without it the indices are the node ids.

        .. deprecated:: 2.16
            ``node_ids`` is the pre-2.16 spelling of ``node_labels``; it emits a
            :class:`DeprecationWarning` and leaves in 3.0.

        ``directed`` defaults to ``True``: a PyG ``edge_index`` is directed by
        convention -- each column is a ``source -> target`` edge, and undirected
        graphs store both directions explicitly. This per-format default differs
        across the constructors -- :meth:`from_networkx` and :meth:`from_igraph`
        infer directedness from the graph, while
        :meth:`from_scipy_sparse_matrix` defaults to ``directed=False``.
        Leaving ``directed`` out emits a :class:`UserWarning`, because the same
        edges as a list of ``(source, target)`` pairs run undirected: pass
        ``directed=True`` or ``directed=False`` to say which reading you mean.

        The ``edge_weight`` parameter -- a 1-D array with one value per edge, or
        ``None`` for unit weights -- matches PyTorch Geometric's ``edge_weight``
        name. Each sibling constructor names its weight parameter after its own
        source library, so the spelling differs by design: :meth:`from_networkx`
        ``weight``, :meth:`from_igraph` ``edge_weights`` / ``vertex_weights``,
        :meth:`from_scipy_sparse_matrix` ``weighted``.
        """
        from .io.edge_index import add_edge_index as _add_edge_index

        node_labels = _renamed_keyword(
            "Network.from_edge_index",
            new_name="node_labels",
            new_value=node_labels,
            old_name="node_ids",
            old_value=node_ids,
            default=None,
        )
        net = cls()
        net.node_id_to_label = _add_edge_index(
            net,
            edge_index,
            edge_weight=edge_weight,
            num_nodes=num_nodes,
            directed=None if directed is _UNSET else directed,
            node_ids=node_labels,
            labels_parameter="node_labels",
        )
        return net

    @classmethod
    def from_hyperedges(
        cls,
        hyperedges: Any,
        *,
        weights: Any = None,
        lazy: bool = True,
    ) -> Network:
        """Build a :class:`Network` from the hyperedges of a hypergraph.

        A hyperedge connects any number of nodes. The hypergraph becomes a
        multilayer network with one layer per hyperedge, so a node gets one
        state node per hyperedge it belongs to and can be in several modules.
        The random walker picks one of its node's hyperedges in proportion to
        the hyperedge weights, and then a node of that hyperedge in proportion
        to the node weights.

        Parameters
        ----------
        hyperedges : iterable or mapping
            One collection of nodes per hyperedge, or a mapping from hyperedge
            to such a collection. Nodes can be integers, strings or other
            hashable labels. A mapping ``{node: weight}`` in place of a
            collection gives the nodes weights in that hyperedge; without it
            they weigh 1.
        weights : iterable or mapping, optional
            Hyperedge weights, one per hyperedge in the same order, or a mapping
            from hyperedge to weight when ``hyperedges`` is a mapping. Default
            is 1 for all.
        lazy : bool, optional
            Whether the walker can pick the node it is at. With ``False`` it
            never visits the same node twice in a row. Default ``True``.

        Returns
        -------
        Network
            A multilayer network. :attr:`node_id_to_label` holds the
            ``{internal_id: label}`` mapping, and layer ``i`` is hyperedge
            number ``i``, counted from 0 in the order given.

        Notes
        -----
        The network runs with the options ``directed``, ``to_nodes`` and a
        ``multilayer_relax_rate`` of 1, which together give this walk. A run can
        set them to something else, where a value equal to the engine's default
        counts as not set.

        The links stored are those within the hyperedges, as many as the sum of
        the squared hyperedge sizes.

        Requires NumPy.

        Examples
        --------
        Four papers and their authors. Cai wrote with both groups and is in
        the module of each:

        >>> import infomap
        >>> network = infomap.Network.from_hyperedges(
        ...     [["Ada", "Bo"], ["Ada", "Bo", "Cai"], ["Cai", "Dag", "Eli"], ["Dag", "Eli"]],
        ...     lazy=False,
        ... )
        >>> result = network.run(seed=123, num_trials=5)
        >>> cai = [node for node in result.nodes(states=True) if node.name == "Cai"]
        >>> [node.layer_id for node in cai], len({node.module_id for node in cai})
        ([1, 2], 2)
        """
        from .io.hyperedges import add_hyperedges as _add_hyperedges

        net = cls()
        net.node_id_to_label = _add_hyperedges(
            net, hyperedges, weights=weights, lazy=lazy
        )
        net._input.option_defaults.update(multilayer_relax_rate=1.0, to_nodes=True)
        return net

    # ----------------------------------------
    # Run
    # ----------------------------------------

    def run(
        self,
        *,
        options: Options | Mapping[str, Any] | None = None,
        seed: int = _UNSET,
        num_trials: int = _UNSET,
        two_level: bool = _UNSET,
        directed: bool | None = _UNSET,
        markov_time: float = _UNSET,
        args: str | None = None,
        initial_partition: Mapping[Any, Any] | None = None,
        **overrides: Any,
    ) -> Result:
        """Run Infomap on this network and return a :class:`Result`.

        This is a thin convenience wrapper: ``net.run(**kw)`` is equivalent to
        ``infomap.run(net, **kw)``, the canonical entry point. It accepts the
        same keywords.

        Parameters
        ----------
        options : Options, mapping, or None, optional
            Configuration rendered to Infomap CLI flags for this run.
        seed, num_trials, two_level, directed, markov_time : optional
            The five common-tier engine options, accepted directly here to match
            :func:`infomap.run` and :meth:`infomap.Infomap.run`. A supplied value
            overrides the ``options`` carrier.
        args : str, optional
            Raw Infomap arguments prepended before the rendered options.
        initial_partition : mapping, optional
            Initial module assignment for this run only, keyed by internal node
            id (``{node_or_state_id: module_id}``) or, for a multilayer network,
            ``{(layer_id, node_id): module_id}``. The internal ids are the ones
            you built the network with (the values of :attr:`node_id_to_label`).
        **overrides
            Any other Infomap engine option, as a keyword argument, forwarded
            to :class:`Options` and matching :func:`infomap.run`. Convenient for
            a one-off; for a reusable or validated configuration prefer
            ``options=Options(...)``, the canonical carrier and full reference.

        Returns
        -------
        Result
            An immutable snapshot of the run.
        """
        from ._run import _warn_inert_output_options

        common = {
            name: value
            for name, value in (
                ("seed", seed),
                ("num_trials", num_trials),
                ("two_level", two_level),
                ("directed", directed),
                ("markov_time", markov_time),
            )
            if value is not _UNSET
        }
        # Advanced engine options passed as bare keywords are no deprecation here,
        # as in infomap.run().
        merged, given = _merge_options(options, {**overrides, **common})
        _warn_inert_output_options(merged, args, engine_emits=merged.silent is False)
        return self._run(args, merged, given, initial_partition, self.node_id_to_label)

    def remove_link(self, source_id: int, target_id: int) -> Network:
        """Remove a link.

        Parameters
        ----------
        source_id : int
        target_id : int
        """
        self._input.removeLink(source_id, target_id)
        return self

    def set_bipartite_start_id(self, start_id: int) -> Network:
        """Set the bipartite start id, returning ``self`` for fluent chaining.

        The chainable form of the :attr:`bipartite_start_id` setter, so a
        bipartite network can be built in a single expression alongside the
        ``add_*`` verbs.
        """
        self._input.setBipartiteStartId(start_id)
        return self

    @property
    def num_nodes(self) -> int:
        """The number of state nodes if a higher-order network, else physical.

        Returns
        -------
        int
            The number of nodes.
        """
        return self._input.numNodes()

    @property
    def num_links(self) -> int:
        """The number of links.

        Returns
        -------
        int
            The number of links.
        """
        return self._input.numLinks()
