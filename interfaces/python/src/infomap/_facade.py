import os
import signal
import sys
import warnings
from collections import namedtuple
from collections.abc import Mapping

# Documented tree-walking iterator/node types returned by ``Infomap.tree`` /
# ``leaf_modules`` / the physical variants (source/api/iterators.rst). Surfaced
# at the package top level so ``from infomap import InfoNode`` and
# ``isinstance(node, infomap.InfomapIterator)`` keep working. Reached through the
# ``_core`` boundary, never ``_swig``/``_bindings`` directly.
from ._builder import _NetworkBuilder
from ._core import (
    Core,
    InfomapIterator,
    InfomapIteratorPhysical,
    InfomapLeafIterator,
    InfomapLeafIteratorPhysical,
    InfomapLeafModuleIterator,
    InfoNode,
    apply_initial_partition,
)
from ._core import build_info as _engine_build_info
from ._core import run as _cli_run
from ._logging import disable_log, enable_log
from ._logging import is_routed as _is_log_routed
from ._options import (
    _UNSET,
    TYPED_PARAMETER_WARNING,
    # The Literal aliases are referenced by the generated __init__/run
    # signatures below, which are evaluated at class-definition time.
    FlowModel,
    InfomapOptions,
    Options,
    OutputFormat,
    _external_stacklevel,
    _merge_options,
    _quote_arg,
    _typed_keywords,
    _warn_advanced_tier_kwargs,
)
from ._results import (
    _InfomapResultsMixin,
    _legacy_reader,
    _warn_method_deprecated,
    entropy,
    perplexity,
    plogp,
)
from ._run import _warn_inert_output_options, run
from ._summary import (
    repr_html as _repr_html,
)
from ._summary import (
    repr_text as _repr_text,
)
from ._summary import (
    summary_data as _summary_data,
)
from .io.edge_index import add_edge_index as _add_edge_index
from .io.export import to_igraph, to_networkx
from .io.igraph import add_igraph_graph as _add_igraph_graph
from .io.igraph import find_igraph_communities
from .io.networkx import add_networkx_graph as _add_networkx_graph
from .io.networkx import find_communities
from .io.scipy import add_scipy_sparse_matrix as _add_scipy_sparse_matrix
from .io.writers import _InfomapWritersMixin
from .network import Network
from .result import Result, TreeNode

MultilayerNode = namedtuple("MultilayerNode", "layer_id, node_id")


__all__ = [
    "InfoNode",
    "Infomap",
    "InfomapIterator",
    "InfomapIteratorPhysical",
    "InfomapLeafIterator",
    "InfomapLeafIteratorPhysical",
    "InfomapLeafModuleIterator",
    "InfomapOptions",
    "MultilayerNode",
    "Network",
    "Options",
    "Result",
    "TreeNode",
    "build_info",
    "disable_log",
    "enable_log",
    "entropy",
    "find_communities",
    "find_igraph_communities",
    "main",
    "perplexity",
    "plogp",
    "run",
    "to_igraph",
    "to_networkx",
]


class Infomap(_NetworkBuilder, _InfomapResultsMixin, _InfomapWritersMixin):
    """A network and a configuration that can be run many times.

    Build a network with the ``add_*`` methods, and call :meth:`run` to get a
    :class:`~infomap.Result`. To run Infomap once, use :func:`infomap.run`, and to
    build a network step by step, use :class:`~infomap.Network`.

    ``seed``, ``num_trials``, ``two_level``, ``directed`` and ``markov_time`` are
    keywords here. Give every other option in :class:`~infomap.Options`, which
    describes them all: ``im.run(options=Options(regularized=True))``.

    Options that write files (``tree``, ``clu``, ``output``, ``out_name`` ...) have
    no effect here. Write from the :class:`~infomap.Result` or the
    :class:`~infomap.Network` instead.

    Examples
    --------
    Build a network, run Infomap, and read the results off the returned
    :class:`~infomap.Result`:

    >>> from infomap import Infomap
    >>> im = Infomap().add_node(1).add_node(2).add_link(1, 2)
    >>> result = im.run()
    >>> result.codelength
    1.0


    Read a network file and inspect a few metrics on the result. Point
    ``read_file`` at your own network file (Pajek, link list, ``*States`` ...);
    the bundled :mod:`infomap.datasets` need no file at all::

        im = Infomap(num_trials=10)
        im.read_file("your-network.net")
        result = im.run()
        result.codelength        # e.g. 3.3858
        result.num_top_modules   # e.g. 3


    Iterate the partition via :meth:`Result.modules` (``node_id -> module_id``)
    or :meth:`Result.nodes` (per-node views):

    >>> from infomap import Infomap
    >>> im = (
    ...     Infomap()
    ...     .add_links(((1, 2), (1, 3), (2, 3), (4, 5), (4, 6), (5, 6), (3, 4)))
    ... )
    >>> result = im.run()
    >>> for node_id, module_id in sorted(result.modules().items()):
    ...     print(node_id, module_id)
    1 1
    2 1
    3 1
    4 2
    5 2
    6 2


    For more examples, see :doc:`/quickstart` and :doc:`/examples/index`.
    """

    def _init_from_options(self, args, options, given):
        _warn_inert_output_options(options, args, engine_emits=options.silent is False)
        # The configuration this instance was built with, kept so a program can
        # log it without a manifest-file round trip (#1026); see `options`.
        self._options = options
        self._network = Network._with_options(args, given)
        self._input = self._network._input
        self._partition = {}
        self.node_id_to_label = {}

    @property
    def _core(self) -> Core:
        return self._network._core

    def _writer_core(self) -> Core:
        return self._core

    @property
    def _result(self):
        """The Result of the latest run(), or None before the first run."""
        return self._network._result

    # === BEGIN generated: Infomap option signatures (scripts/generate_binding_options.py) ===
    def __init__(
        self,
        args: str | None = None,
        include_self_links: bool | None = None,
        skip_adjust_bipartite_flow: bool = False,
        bipartite_teleportation: bool = False,
        weight_threshold: float | None = None,
        no_self_links: bool = False,
        node_limit: int | None = None,
        matchable_multilayer_ids: int | None = None,
        cluster_data: str | os.PathLike[str] | None = None,
        assign_to_neighbouring_module: bool = False,
        meta_data: str | os.PathLike[str] | None = None,
        meta_data_rate: float = 1.0,
        meta_data_unweighted: bool = False,
        no_infomap: bool = False,
        out_name: str | None = None,
        no_file_output: bool = False,
        tree: bool = False,
        ftree: bool = False,
        clu: bool = False,
        clu_level: int | None = None,
        output: list[OutputFormat] | tuple[OutputFormat, ...] | None = None,
        hide_bipartite_nodes: bool = False,
        print_all_trials: bool = False,
        no_overwrite: bool = False,
        print_config_fingerprint: bool = False,
        timing_json: str | os.PathLike[str] | None = None,
        summary_json: str | os.PathLike[str] | None = None,
        manifest_json: str | os.PathLike[str] | None = None,
        memory_report: bool = False,
        trial_offset: int | None = None,
        trial_results: str | os.PathLike[str] | None = None,
        no_final_output: bool = False,
        verbosity_level: int = 1,
        silent: bool = _UNSET,
        pretty: bool | None = None,
        two_level: bool = _UNSET,
        flow_model: FlowModel | None = None,
        directed: bool | None = _UNSET,
        recorded_teleportation: bool = False,
        use_node_weights_as_flow: bool = False,
        to_nodes: bool = False,
        teleportation_probability: float = 0.15,
        max_flow_iterations: int = 0,
        min_flow_iterations: int = 50,
        flow_tolerance: float = 1e-15,
        regularized: bool = False,
        regularization_strength: float = 1.0,
        intra_regularization_strength: float = 1.0,
        inter_regularization_strength: float = 1.0,
        multilayer_skip_absent_nodes: bool = False,
        bipartite_map_equation: bool = False,
        node_type_flipping_rate: float = 0.0,
        entropy_corrected: bool = False,
        entropy_correction_strength: float = 1.0,
        markov_time: float = _UNSET,
        variable_markov_time: bool = False,
        variable_markov_damping: float = 1.0,
        variable_markov_min_scale: float = 1.0,
        preferred_number_of_modules: int | None = None,
        preferred_number_of_levels: int | None = None,
        preferred_number_of_levels_strength: float = 1.0,
        multilayer_relax_rate: float = 0.15,
        multilayer_relax_limit: int = -1,
        multilayer_relax_limit_up: int = -1,
        multilayer_relax_limit_down: int = -1,
        multilayer_relax_by_jsd: bool = False,
        multilayer_relax_to_self: bool = False,
        multilayer_layerwise_start: bool = False,
        non_redundant: bool = False,
        seed: int = _UNSET,
        num_trials: int = _UNSET,
        core_loop_limit: int = 10,
        core_level_limit: int | None = None,
        tune_iteration_limit: int | None = None,
        core_loop_codelength_threshold: float = 1e-10,
        tune_iteration_relative_threshold: float = 1e-05,
        fast_hierarchical_solution: int | None = None,
        columnar: bool = False,
        inner_parallelization: bool = False,
        parallel_trials: bool = False,
        converge: bool = False,
        num_threads: str | int | None = None,
        threads: str | int | None = None,
        prefer_modular_solution: bool = False,
        num_random_moves: int = 5,
        max_degree_for_random_moves: int = 2,
        options: Options | Mapping | None = None,
    ) -> None:
        """Create a new Infomap instance.

        Every option of :class:`Options` can be given as a keyword argument.

        .. deprecated:: 2.15
            The keywords that are not described below leave this signature in
            3.0. Give them in ``options`` instead. :class:`Options` describes
            them, and says what replaces those that leave it as well.
            ``pretty`` has no effect.

        Parameters
        ----------
        args : str, optional
            Raw Infomap arguments to prepend before rendered keyword options.
        options : Options, mapping, or None, optional
            An ``Options`` object or a mapping, for any option. A keyword argument
            replaces the same option in it. One that leaves this signature in 3.0 does
            so only when its value is not the default.
        two_level : bool, optional
            Optimize a two-level partition instead of the default multi-level hierarchy.
            Not needed to get a flat partition: result.modules() gives each node its top
            module on any result. Pass it when the two-level solution itself is what you
            want (default False).
        directed : bool, optional
            Treat input links as directed. Shorthand for --flow-model directed (default
            None).
        markov_time : float, optional
            Scale link flow to change the cost of moving between modules. Higher values
            result in fewer modules (default 1.0).
        seed : int, optional
            Set the random number generator seed for reproducible results (default 123).
        num_trials : int, optional
            Run this many independent trials and keep the best solution (default 1).
        """
        if pretty is not None:
            warnings.warn(
                "pretty is deprecated and has no effect",
                TYPED_PARAMETER_WARNING,
                stacklevel=_external_stacklevel(),
            )
        _warn_advanced_tier_kwargs(locals())
        merged, given = _merge_options(options, _typed_keywords(locals()))
        self._init_from_options(args, merged, given)

    def run(
        self,
        args: str | None = None,
        initial_partition: dict | None = None,
        include_self_links: bool | None = None,
        skip_adjust_bipartite_flow: bool = False,
        bipartite_teleportation: bool = False,
        weight_threshold: float | None = None,
        no_self_links: bool = False,
        node_limit: int | None = None,
        matchable_multilayer_ids: int | None = None,
        cluster_data: str | os.PathLike[str] | None = None,
        assign_to_neighbouring_module: bool = False,
        meta_data: str | os.PathLike[str] | None = None,
        meta_data_rate: float = 1.0,
        meta_data_unweighted: bool = False,
        no_infomap: bool = False,
        out_name: str | None = None,
        no_file_output: bool = False,
        tree: bool = False,
        ftree: bool = False,
        clu: bool = False,
        clu_level: int | None = None,
        output: list[OutputFormat] | tuple[OutputFormat, ...] | None = None,
        hide_bipartite_nodes: bool = False,
        print_all_trials: bool = False,
        no_overwrite: bool = False,
        print_config_fingerprint: bool = False,
        timing_json: str | os.PathLike[str] | None = None,
        summary_json: str | os.PathLike[str] | None = None,
        manifest_json: str | os.PathLike[str] | None = None,
        memory_report: bool = False,
        trial_offset: int | None = None,
        trial_results: str | os.PathLike[str] | None = None,
        no_final_output: bool = False,
        verbosity_level: int = 1,
        silent: bool = _UNSET,
        pretty: bool | None = None,
        two_level: bool = _UNSET,
        flow_model: FlowModel | None = None,
        directed: bool | None = _UNSET,
        recorded_teleportation: bool = False,
        use_node_weights_as_flow: bool = False,
        to_nodes: bool = False,
        teleportation_probability: float = 0.15,
        max_flow_iterations: int = 0,
        min_flow_iterations: int = 50,
        flow_tolerance: float = 1e-15,
        regularized: bool = False,
        regularization_strength: float = 1.0,
        intra_regularization_strength: float = 1.0,
        inter_regularization_strength: float = 1.0,
        multilayer_skip_absent_nodes: bool = False,
        bipartite_map_equation: bool = False,
        node_type_flipping_rate: float = 0.0,
        entropy_corrected: bool = False,
        entropy_correction_strength: float = 1.0,
        markov_time: float = _UNSET,
        variable_markov_time: bool = False,
        variable_markov_damping: float = 1.0,
        variable_markov_min_scale: float = 1.0,
        preferred_number_of_modules: int | None = None,
        preferred_number_of_levels: int | None = None,
        preferred_number_of_levels_strength: float = 1.0,
        multilayer_relax_rate: float = 0.15,
        multilayer_relax_limit: int = -1,
        multilayer_relax_limit_up: int = -1,
        multilayer_relax_limit_down: int = -1,
        multilayer_relax_by_jsd: bool = False,
        multilayer_relax_to_self: bool = False,
        multilayer_layerwise_start: bool = False,
        non_redundant: bool = False,
        seed: int = _UNSET,
        num_trials: int = _UNSET,
        core_loop_limit: int = 10,
        core_level_limit: int | None = None,
        tune_iteration_limit: int | None = None,
        core_loop_codelength_threshold: float = 1e-10,
        tune_iteration_relative_threshold: float = 1e-05,
        fast_hierarchical_solution: int | None = None,
        columnar: bool = False,
        inner_parallelization: bool = False,
        parallel_trials: bool = False,
        converge: bool = False,
        num_threads: str | int | None = None,
        threads: str | int | None = None,
        prefer_modular_solution: bool = False,
        num_random_moves: int = 5,
        max_degree_for_random_moves: int = 2,
        options: Options | Mapping | None = None,
    ) -> "Result":
        """Run Infomap.

        The per-option keyword arguments match :class:`Infomap` and are
        documented there; :class:`Options` is the full parameter
        reference.

        An option given here replaces the one given at construction, for this
        run only. Other options keep the values from there.

        Parameters
        ----------
        args : str, optional
            Raw Infomap arguments to prepend before rendered keyword options.
        initial_partition : dict, optional
            Initial partition to use for this run only. See initial_partition.
        options : Options, mapping, or None, optional
            An ``Options`` object or a mapping, for any option. A keyword argument
            replaces the same option in it. One that leaves this signature in 3.0 does
            so only when its value is not the default.

        Returns
        -------
        Result
            The result of this run. See :class:`~infomap.Result`.

        See Also
        --------
        initial_partition
        """
        if pretty is not None:
            warnings.warn(
                "pretty is deprecated and has no effect",
                TYPED_PARAMETER_WARNING,
                stacklevel=_external_stacklevel(),
            )
        _warn_advanced_tier_kwargs(locals())
        merged, given = _merge_options(options, _typed_keywords(locals()))
        return self._run_from_options(args, initial_partition, merged, given)

    # === END generated ===

    def __repr__(self):
        return _repr_text(self)

    def summary(self):
        """Return a compact dictionary describing this instance's state.

        A *state card* for the stateful builder (it also backs the notebook
        HTML repr). Before :meth:`run` it holds loaded network counts and
        higher-order state-node information, with ``status`` set to
        ``"not run"``; after :meth:`run` it also includes module counts,
        codelength components, entropy rate, and elapsed time. Module counts use
        the short card keys (``top_modules``, ``levels``, ``leaf_modules``).

        This is not :meth:`Result.summary`. For a finished run's result metrics
        as a one-row-per-run record -- keyed by the :class:`Result` property
        names (``num_top_modules``, ``num_levels``), the shape for collecting a
        sweep into a :class:`pandas.DataFrame` -- read ``summary()`` off the
        ``Result`` that :meth:`run` returns instead.

        See Also
        --------
        Result.summary : the returned run's result metrics as a sweep row.
        """
        return _summary_data(self)

    def _repr_html_(self):
        return _repr_html(self)

    @classmethod
    def from_options(cls, options, args=None):
        """Create an :class:`Infomap` instance from :class:`Options`.

        .. deprecated:: 2.15
            Pass options to :func:`infomap.run` or :meth:`Infomap.run`
            instead, e.g. ``infomap.run(graph, options=options)``.
        """
        _warn_method_deprecated(
            "from_options",
            "pass options to infomap.run() instead, e.g. "
            "infomap.run(graph, options=options).",
        )
        if not isinstance(options, Options):
            raise TypeError("options must be an Options instance")
        # As the carrier, not flattened: its removed fields were announced where
        # it was built and must not be re-announced by the merge (#915).
        return cls(args=args, options=options)

    @classmethod
    def from_scipy_sparse_matrix(
        cls,
        A,
        *,
        directed=False,
        weighted=True,
        node_ids=None,
        args=None,
        **infomap_options,
    ):
        """Create an :class:`Infomap` instance from a SciPy sparse adjacency matrix.

        .. deprecated:: 2.15
            Use :meth:`Network.from_scipy_sparse_matrix` or
            ``infomap.run(matrix)``.
        """
        _warn_method_deprecated(
            "from_scipy_sparse_matrix",
            "use Network.from_scipy_sparse_matrix() or infomap.run(matrix) instead.",
        )
        im = cls(args=args, **infomap_options)
        im.add_scipy_sparse_matrix(
            A,
            directed=directed,
            weighted=weighted,
            node_ids=node_ids,
        )
        return im

    @classmethod
    def from_edge_index(
        cls,
        edge_index,
        *,
        edge_weight=None,
        num_nodes=None,
        directed=True,
        node_ids=None,
        args=None,
        **infomap_options,
    ):
        """Create an :class:`Infomap` instance from a PyG-style edge index.

        .. deprecated:: 2.15
            Use :meth:`Network.from_edge_index` or ``infomap.run(edge_index)``.
        """
        _warn_method_deprecated(
            "from_edge_index",
            "use Network.from_edge_index() or infomap.run(edge_index) instead.",
        )
        im = cls(args=args, **infomap_options)
        im.add_edge_index(
            edge_index,
            edge_weight=edge_weight,
            num_nodes=num_nodes,
            directed=directed,
            node_ids=node_ids,
        )
        return im

    # ----------------------------------------
    # Input
    # ----------------------------------------

    def remove_link(self, source_id: int, target_id: int) -> bool:
        """Remove a link.

        Notes
        -----
        Removing links will not remove nodes if they become disconnected.

        See Also
        --------
        add_link

        Parameters
        ----------
        source_id : int
        target_id : int

        Returns
        -------
        bool
            ``True`` if the link existed and was removed.
        """
        return self._input.removeLink(source_id, target_id)

    def add_networkx_graph(
        self,
        g,
        weight="weight",
        node_id="node_id",
        layer_id="layer_id",
        multilayer_inter_intra_format=True,
        meta_attribute=None,
    ):
        """Add a NetworkX graph.

        Uses weighted links if present on the `weight` attribute.
        Treats the graph as a state network if the `node_id` attribute
        is present and as a multilayer network if also the `layer_id`
        attribute is present on the nodes.

        Examples
        --------

        >>> import networkx as nx
        >>> from infomap import Infomap
        >>> G = nx.Graph([("a", "b"), ("a", "c")])
        >>> im = Infomap()
        >>> mapping = im.add_networkx_graph(G)
        >>> mapping
        {0: 'a', 1: 'b', 2: 'c'}
        >>> result = im.run()
        >>> for node in result.nodes():
        ...     print(node.node_id, node.module_id, node.flow, mapping[node.node_id])
        0 1 0.5 a
        1 1 0.25 b
        2 1 0.25 c

        Usage with a state network

        >>> import networkx as nx
        >>> from infomap import Infomap
        >>> G = nx.Graph()
        >>> G.add_node("a", node_id=1)
        >>> G.add_node("b", node_id=2)
        >>> G.add_node("c", node_id=3)
        >>> G.add_node("d", node_id=1)
        >>> G.add_node("e", node_id=4)
        >>> G.add_node("f", node_id=5)
        >>> G.add_edge("a", "b")
        >>> G.add_edge("a", "c")
        >>> G.add_edge("b", "c")
        >>> G.add_edge("d", "e")
        >>> G.add_edge("d", "f")
        >>> G.add_edge("e", "f")
        >>> im = Infomap()
        >>> mapping = im.add_networkx_graph(G)
        >>> mapping
        {0: 'a', 1: 'b', 2: 'c', 3: 'd', 4: 'e', 5: 'f'}
        >>> result = im.run()
        >>> for node in result.nodes(states=True):
        ...     print(node.state_id, node.node_id, node.module_id, node.flow)
        0 1 1 0.16666666666666666
        1 2 1 0.16666666666666666
        2 3 1 0.16666666666666666
        3 1 2 0.16666666666666666
        4 4 2 0.16666666666666666
        5 5 2 0.16666666666666666

        Usage with a multilayer network

        >>> import networkx as nx
        >>> from infomap import Infomap
        >>> G = nx.Graph()
        >>> G.add_node(11, node_id=1, layer_id=1)
        >>> G.add_node(21, node_id=2, layer_id=1)
        >>> G.add_node(22, node_id=2, layer_id=2)
        >>> G.add_node(32, node_id=3, layer_id=2)
        >>> G.add_edge(11, 21, weight=2)
        >>> G.add_edge(22, 32)
        >>> im = Infomap()
        >>> mapping = im.add_networkx_graph(G)
        >>> result = im.run()
        >>> for node in sorted(result.nodes(states=True), key=lambda n: n.state_id):
        ...     print(node.state_id, node.module_id, f"{node.flow:.2f}", node.node_id, node.layer_id)
        11 1 0.28 1 1
        21 1 0.28 2 1
        22 2 0.22 2 2
        32 2 0.22 3 2

        Notes
        -----
        Transforms non-int labels to unique int ids.
        Assumes that all nodes are of the same type.
        If node type is string, they are added as names
        to Infomap.
        If the NetworkX graph is directed (``nx.DiGraph``), and no flow
        model has been specified in the constructor, this method
        sets the ``directed`` flag to ``True``.

        Parameters
        ----------
        g : nx.Graph
            A NetworkX graph.
        weight : str, optional
            Key to look up link weight in edge data if present. Default
            ``"weight"``.
        node_id : str, optional
            Node attribute for physical node ids, implying a state network.
        layer_id : str, optional
            Node attribute for layer ids, implying a multilayer network.
        multilayer_inter_intra_format : bool, optional
            Use intra/inter format to simulate inter-layer links. Default
            ``True``.
        meta_attribute : str, optional
            Node attribute to read categorical metadata from, for use with
            the meta-data map equation. Values are encoded to integers in
            first-seen order and set as Infomap metadata; nodes with missing
            values are skipped. Raises :class:`ValueError` if the attribute
            is not set on any node.

        Returns
        -------
        dict
            Dict with the internal node ids as keys and original labels as
            values.

        Notes
        -----
        Directedness is auto-detected via ``g.is_directed()`` (see above). The
        graph-library adapters diverge on this: networkx and igraph auto-detect,
        :meth:`add_scipy_sparse_matrix` defaults ``directed=False``, and
        :meth:`add_edge_index` defaults ``directed=True``. They also name their
        weight parameter differently: networkx ``weight``, igraph
        ``edge_weights``, scipy ``weighted`` (bool), edge_index ``edge_weight``.

        Parallel edges in an ``nx.MultiGraph``/``nx.MultiDiGraph`` are each
        forwarded to ``add_link`` and self-loops are passed through.

        .. deprecated:: 2.15
            Use :meth:`Network.from_networkx` or ``infomap.run(graph)``.
        """
        self.node_id_to_label = _add_networkx_graph(
            self,
            g,
            weight=weight,
            node_id=node_id,
            layer_id=layer_id,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )
        return self.node_id_to_label

    def add_scipy_sparse_matrix(self, A, directed=False, weighted=True, node_ids=None):
        """Add links and nodes from a SciPy sparse adjacency matrix.

        Parameters
        ----------
        A : scipy.sparse matrix or array
            Square sparse adjacency matrix.
        directed : bool, optional
            Interpret ``A[i, j]`` as a directed edge from row ``i`` to column
            ``j``. Default ``False``.
        weighted : bool, optional
            Use sparse matrix values as link weights. If ``False``, every
            nonzero entry is treated as weight ``1.0``. Default ``True``.
        node_ids : sequence, optional
            External node ids in matrix row order. If omitted, ``0..n-1`` is
            used.

        Returns
        -------
        dict
            Dict with internal integer node ids as keys and external node ids
            as values.

        Notes
        -----
        Unlike the networkx/igraph adapters (which auto-detect directedness via
        ``is_directed()``), this adapter defaults ``directed=False`` and names
        its weight control ``weighted`` (a bool). :meth:`add_edge_index` instead
        defaults ``directed=True``.

        .. deprecated:: 2.15
            Use :meth:`Network.from_scipy_sparse_matrix` or
            ``infomap.run(matrix)``.
        """
        self.node_id_to_label = _add_scipy_sparse_matrix(
            self,
            A,
            directed=directed,
            weighted=weighted,
            node_ids=node_ids,
        )
        return self.node_id_to_label

    def add_edge_index(
        self,
        edge_index,
        edge_weight=None,
        num_nodes=None,
        directed: bool | None = True,
        node_ids=None,
    ):
        """Add links and nodes from a PyG-style edge index.

        Parameters
        ----------
        edge_index : array-like
            Two-row edge index where row 0 contains source node ids and row 1
            contains target node ids.
        edge_weight : array-like, optional
            One-dimensional edge weights with one value per edge. If omitted,
            every edge is treated as weight ``1.0``.
        num_nodes : int, optional
            Total number of nodes. Pass this to preserve isolated nodes.
        directed : bool, optional
            Interpret edges as directed. Default ``True``. ``None`` does so too,
            and warns that the direction was not given.
        node_ids : sequence, optional
            External node ids in internal node order. If omitted, ``0..n-1`` is
            used.

        Returns
        -------
        dict
            Dict with internal integer node ids as keys and external node ids
            as values.

        Notes
        -----
        Unlike the networkx/igraph adapters (which auto-detect directedness via
        ``is_directed()``), this adapter defaults ``directed=True`` and names its
        weight parameter ``edge_weight``. :meth:`add_scipy_sparse_matrix` instead
        defaults ``directed=False``.

        .. deprecated:: 2.15
            Use :meth:`Network.from_edge_index` or ``infomap.run(edge_index)``.
        """
        self.node_id_to_label = _add_edge_index(
            self,
            edge_index,
            edge_weight=edge_weight,
            num_nodes=num_nodes,
            directed=directed,
            node_ids=node_ids,
        )
        return self.node_id_to_label

    def add_igraph_graph(
        self,
        g,
        edge_weights=None,
        vertex_weights=None,
        node_id="node_id",
        layer_id="layer_id",
        meta_attribute=None,
        multilayer_inter_intra_format=True,
    ):
        """Add a python-igraph graph.

        This method imports igraph lazily, so igraph is not required unless
        this method is used. It uses igraph's zero-based vertex indices as
        state/internal ids, uses the ``name`` vertex attribute as Infomap node
        names when present, and treats ``node_id``/``layer_id`` vertex
        attributes as state/multilayer metadata.

        Parameters
        ----------
        g : igraph.Graph
            A python-igraph graph.
        edge_weights : str, sequence, or None, optional
            Edge weight attribute name or an explicit sequence with one value
            per edge. Default ``None`` auto-detects a ``"weight"`` edge
            attribute (mirroring the networkx adapter) and uses it when present,
            treating the graph as unweighted otherwise. Pass an explicit
            sequence of unit weights to force an unweighted run of a graph that
            carries a ``"weight"`` attribute.
        vertex_weights : None, optional
            Accepted for igraph API familiarity but not supported yet.
        node_id : str, optional
            Vertex attribute for physical node ids, implying a state network.
        layer_id : str, optional
            Vertex attribute for layer ids, implying a multilayer network when
            ``node_id`` is also present.
        meta_attribute : str, optional
            Vertex attribute to read categorical metadata from, for use with
            the meta-data map equation. Values are encoded to integers in
            first-seen order and set as Infomap metadata; vertices with
            missing values are skipped. Raises :class:`ValueError` if the
            attribute does not exist.
        multilayer_inter_intra_format : bool, optional
            Use intra/inter format to simulate inter-layer links. Default
            ``True``.

        Returns
        -------
        dict
            Dict with igraph vertex indices as keys and vertex names as values
            when names are present, otherwise vertex indices as values.

        Notes
        -----
        Directedness is auto-detected via ``g.is_directed()`` (as for networkx).
        The graph-library adapters diverge on this: networkx and igraph
        auto-detect, :meth:`add_scipy_sparse_matrix` defaults ``directed=False``,
        and :meth:`add_edge_index` defaults ``directed=True``. They also name
        their weight parameter differently: igraph ``edge_weights``, networkx
        ``weight``, scipy ``weighted`` (bool), edge_index ``edge_weight``.

        .. deprecated:: 2.15
            Use :meth:`Network.from_igraph` or ``infomap.run(graph)``.
        """
        self.node_id_to_label = _add_igraph_graph(
            self,
            g,
            edge_weights=edge_weights,
            vertex_weights=vertex_weights,
            node_id=node_id,
            layer_id=layer_id,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )
        return self.node_id_to_label

    # ----------------------------------------
    # Run
    # ----------------------------------------

    @property
    def initial_partition(self):
        """Get or set the initial partition.

        This is a initial configuration of nodes into modules where Infomap
        will start the optimizer.

        Examples
        --------

        >>> from infomap import Infomap, Options
        >>> im = (
        ...     Infomap()
        ...     .add_node(1)
        ...     .add_node(2)
        ...     .add_node(3)
        ...     .add_node(4)
        ...     .add_link(1, 2)
        ...     .add_link(1, 3)
        ...     .add_link(2, 3)
        ...     .add_link(2, 4)
        ... )
        >>> im.initial_partition = {
        ...     1: 0,
        ...     2: 0,
        ...     3: 1,
        ...     4: 1
        ... }
        >>> result = im.run(options=Options(no_infomap=True))
        >>> result.codelength
        3.4056


        Notes
        -----
        The initial partition is saved between runs.
        If you want to use an initial partition for one run only,
        use ``run(initial_partition=partition)``.

        For a multilayer network you can key the partition by physical identity
        instead of state ids, using ``(layer_id, node_id)`` tuples (or
        :class:`MultilayerNode`) as keys. The resolution to internally generated
        state ids is deferred until the network is built when you call
        :meth:`run`.

        >>> from infomap import Infomap, MultilayerNode
        >>> im = (
        ...     Infomap()
        ...     .add_multilayer_intra_link(1, 1, 2)
        ...     .add_multilayer_intra_link(2, 1, 3)
        ... )
        >>> im.initial_partition = {(1, 1): 0, MultilayerNode(2, 1): 1}

        Parameters
        ----------
        module_ids : dict, or None
            Either ``{node_or_state_id: module_id}`` (integers) or, for a
            multilayer network, ``{(layer_id, node_id): module_id}``.

        Returns
        -------
        dict
            The initial partition as last set.
        """
        return dict(self._partition)

    @initial_partition.setter
    def initial_partition(self, module_ids):
        # Set on an engine here as well, so that a bad value fails where it is given
        self._partition = apply_initial_partition(self._network._new_core(), module_ids)

    def _run_from_options(self, args, initial_partition, options, given):
        _warn_inert_output_options(
            options,
            args,
            engine_emits=_is_log_routed()
            or given.get("silent", self._options.silent) is False,
        )
        if initial_partition is None:
            initial_partition = self._partition
        return self._network._run(
            args, options, given, initial_partition, self.node_id_to_label
        )

    def run_with_options(self, options, *, args=None, initial_partition=None):
        """Run Infomap using a reusable :class:`Options` instance.

        .. deprecated:: 2.15
            Use ``infomap.run(input, options=options)`` instead.
        """
        _warn_method_deprecated(
            "run_with_options",
            "use infomap.run(input, options=options) instead.",
        )
        if not isinstance(options, Options):
            raise TypeError("options must be an Options instance")
        # As the carrier, not flattened (see from_options).
        return self.run(
            args=args,
            initial_partition=initial_partition,
            options=options,
        )

    @property
    def options(self) -> Options:
        """The :class:`Options` this instance was constructed with.

        The merged result of the ``options=`` carrier and the keyword
        arguments given to :class:`Infomap`, resolved once at construction and
        kept so a program can record what it ran without a manifest-file round
        trip. Per-run keywords passed to :meth:`run` are not folded in; the
        engine's own view of the configuration a run actually used, including
        those, is :meth:`Result.provenance` (its ``"config"`` entry).

        .. versionadded:: 2.16
        """
        return self._options

    @property
    @_legacy_reader("result.codelength")
    def codelength(self):
        """Get the total (hierarchical) codelength.

        See Also
        --------
        index_codelength
        module_codelength

        Returns
        -------
        float
            The codelength

        .. deprecated:: 2.15
            Use ``result = im.run(); result.codelength``.
        """
        return self._core.codelength()

    @property
    @_legacy_reader("result.codelengths")
    def codelengths(self):
        """Get the total (hierarchical) codelength for each trial.

        See Also
        --------
        codelength

        Returns
        -------
        tuple of float
            The codelengths for each trial

        .. deprecated:: 2.15
            Use ``result = im.run(); result.codelengths``.
        """
        return self._core.codelengths()

    @property
    @_legacy_reader("result.elapsed_time")
    def elapsed_time(self):
        """Get the elapsed run time in seconds.

        Returns
        -------
        float
            The elapsed run time in seconds.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.elapsed_time``.
        """
        return self._core.elapsedTime()


def build_info():
    """Report how the compiled Infomap extension was built.

    Returns
    -------
    dict
        A dict with an ``enabled_features`` tuple naming the optional
        features the native engine was compiled with (empty for a standard
        build).

    Examples
    --------
    >>> import infomap
    >>> sorted(infomap.build_info())
    ['enabled_features']
    """
    return _engine_build_info()


def _end_by_signal(signum):
    """End this process by ``signum``, as if nothing had handled the signal.

    Called once an interrupted run has shut down. Exiting with 130 instead
    gives a shell the same ``$?`` but not the same wait status, and a shell
    stops a script or a loop on Ctrl-C only when the child it waited for was
    itself killed by SIGINT: a child that exits normally is taken to have
    handled the key press, so a loop cancelled one run and started the next.
    The interpreter ends the same way when a ``KeyboardInterrupt`` goes
    uncaught.

    Nothing after the signal runs, so what Python still holds is flushed here.
    """
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.flush()
        except (OSError, ValueError):
            # A closed stream, or one whose reader is gone: nothing more can
            # be delivered there, and the process still has to end by the
            # signal rather than by a traceback about the flush.
            pass
    signal.signal(signum, signal.SIG_DFL)
    signal.raise_signal(signum)


def main():
    """Run the ``infomap`` command-line interface.

    This is the console-script entry point behind the ``infomap`` command
    (and ``python -m infomap``): it joins ``sys.argv[1:]`` into a native CLI
    invocation and returns the process exit code, suitable for
    ``sys.exit``.

    A keyboard interrupt cancels the run cooperatively and prints
    ``Interrupted.``, with no traceback. So does SIGTERM, unless the caller
    has already decided what SIGTERM does. On POSIX the process then ends by
    the signal that stopped it, like the native command line; on Windows,
    which has no signal death to report, ``main`` returns 130.
    """
    args = " ".join(_quote_arg(arg) for arg in sys.argv[1:])
    stopped_by = signal.SIGINT
    handles_sigterm = False

    def stop_on_sigterm(signum, _frame):
        # Raised where the engine polls for a pending interrupt, so SIGTERM
        # takes the path Ctrl-C already has. Once only: one request can arrive
        # as two signals (GNU timeout signals its child and then the child's
        # process group), and a second raise would land in the shutdown.
        nonlocal stopped_by
        if stopped_by != signum:
            stopped_by = signum
            raise KeyboardInterrupt

    try:
        try:
            # SLURM time limits, `timeout` and preemption send SIGTERM. Left at
            # its default it killed the run where it stood: without a word,
            # and with the temporary file behind it when that was in the
            # middle of writing a result. A disposition someone else chose
            # (ignored, or a handler of the host application's) is theirs to
            # keep.
            if (
                sys.platform != "win32"
                and signal.getsignal(signal.SIGTERM) == signal.SIG_DFL
            ):
                try:
                    signal.signal(signal.SIGTERM, stop_on_sigterm)
                    handles_sigterm = True
                except ValueError:
                    pass  # not the main thread, which is where signals arrive
            return _cli_run(args)
        finally:
            if handles_sigterm:
                signal.signal(signal.SIGTERM, signal.SIG_DFL)
    except KeyboardInterrupt:
        # Cancelled cooperatively, so the engine has already shut down. Leave
        # like the native CLI — a clean message, then the signal itself.
        print("Interrupted.", file=sys.stderr)
        if sys.platform != "win32":
            _end_by_signal(stopped_by)
        return 130


if __name__ == "__main__":
    sys.exit(main())
