import os
import signal
import sys
import warnings
import weakref
from collections import namedtuple
from collections.abc import Mapping
from contextlib import contextmanager
from typing import Any

# Documented tree-walking iterator/node types returned by ``Infomap.tree`` /
# ``leaf_modules`` / the physical variants (source/api/iterators.rst). Surfaced
# at the package top level so ``from infomap import InfoNode`` and
# ``isinstance(node, infomap.InfomapIterator)`` keep working. Reached through the
# ``_core`` boundary, never ``_swig``/``_bindings`` directly.
from ._core import (
    Core,
    InfomapIterator,
    InfomapIteratorPhysical,
    InfomapLeafIterator,
    InfomapLeafIteratorPhysical,
    InfomapLeafModuleIterator,
    InfoNode,
    _with_inferred_flow_model,
    _with_owner,
    apply_initial_partition,
)
from ._core import build_info as _engine_build_info
from ._core import run as _cli_run
from ._information import entropy, perplexity, plogp
from ._logging import apply_engine_log_overrides as _apply_engine_log_overrides
from ._logging import disable_log, enable_log
from ._logging import engine_log_routing as _engine_log_routing
from ._logging import is_routed as _is_log_routed
from ._network_input import add_bulk_links as _add_bulk_links
from ._network_input import add_nodes as _add_nodes
from ._network_input import add_state_nodes as _add_state_nodes
from ._network_input import first_order_unpacker as _first_order_unpacker
from ._network_input import flat_multilayer_unpacker as _flat_multilayer_unpacker
from ._network_input import link_type_error as _link_type_error
from ._network_input import paired_multilayer_unpacker as _paired_multilayer_unpacker
from ._network_input import set_names as _set_names
from ._options import (
    _UNSET,
    InfomapOptions,
    Options,
    _construct_args,
    _given,
    _merge_options,
    _quote_arg,
)
from ._removed import missing_member_error, reject_removed_keywords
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
from .errors import NetworkParseError, _translate_engine_errors
from .io.edge_index import add_edge_index as _add_edge_index
from .io.export import to_igraph, to_networkx
from .io.igraph import add_igraph_graph as _add_igraph_graph
from .io.igraph import find_igraph_communities
from .io.networkx import add_networkx_graph as _add_networkx_graph
from .io.networkx import find_communities
from .io.scipy import add_scipy_sparse_matrix as _add_scipy_sparse_matrix
from .io.writers import _InfomapWritersMixin
from .network import Network
from .result import Result, TreeNode, build_result, retire_previous_result


def _package_construct_args():
    if __package__ is None:
        return _construct_args
    package_module = sys.modules.get(__package__)
    if package_module is None:
        return _construct_args
    return getattr(package_module, "_construct_args", _construct_args)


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


class _InfomapType(type):
    """Lets a removed class method, such as ``Infomap.from_options``, raise the
    error that names its replacement."""

    def __getattr__(cls, name):
        raise missing_member_error(name)


class Infomap(_InfomapWritersMixin, metaclass=_InfomapType):
    """The stateful entry point to the algorithm: build a network with the
    ``add_*`` verbs, then call :meth:`run` to get an immutable
    :class:`~infomap.Result`. Internally it composes a :class:`~infomap.Network`
    (input) and an :class:`~infomap.Options` config over a single ``Core``
    boundary to the SWIG-compiled engine, rather than exposing that engine
    directly. For one-shot use prefer the functional :func:`infomap.run`; for
    incremental construction prefer :class:`~infomap.Network`.

    ``seed``, ``num_trials``, ``two_level``, ``directed`` and ``markov_time`` are
    keywords here. Every other engine option is carried by
    :class:`~infomap.Options`: ``Infomap(options=Options(regularized=True))``.
    Output files are written from the :class:`~infomap.Result` and the
    :class:`~infomap.Network`.

    Examples
    --------
    Build a network, run Infomap, and read the results off the returned
    :class:`~infomap.Result`:

    >>> from infomap import Infomap
    >>> im = Infomap()
    >>> im.add_node(1)
    >>> im.add_node(2)
    >>> im.add_link(1, 2)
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
    >>> im = Infomap()
    >>> im.add_links(((1, 2), (1, 3), (2, 3), (4, 5), (4, 6), (5, 6), (3, 4)))
    >>> result = im.run()
    >>> for node_id, module_id in sorted(result.modules().items()):
    ...     print(node_id, module_id)
    1 1
    2 1
    3 1
    4 2
    5 2
    6 2


    ``run()`` returns an immutable :class:`~infomap.Result`; read collections
    via methods (``result.modules()``, ``result.nodes()``, ``result.tree()``,
    ``result.links()``, ``result.to_dataframe()``) and scalars via properties
    (``result.codelength``, ``result.num_top_modules``).

    For more examples, see :doc:`/quickstart` and :doc:`/examples/index`.
    """

    def _init_from_options(self, args, options):
        # engine_emits: a classic silent=False construction leaves the engine
        # writing to stdout for life, where verbosity_level is effective (so it
        # is not flagged inert). Read the raw option before the routed override
        # below strips silent.
        _warn_inert_output_options(options, args, engine_emits=options.silent is False)
        # In routed log mode (handlers on the "infomap" logger), logging is
        # the emission control: strip --silent from the constructor args (the
        # C++ engine composes constructor + run args additively, so a --silent
        # baked in here could never be undone at run time) and let a
        # DEBUG-enabled logger raise the engine verbosity.
        kwargs = _apply_engine_log_overrides(options.to_kwargs())
        # Remembered so run() can explain why a routed run of an instance
        # constructed *before* logging was configured produces no records.
        self._engine_constructed_silent = bool(kwargs.get("silent", True))
        # The stale-silent advisory in _run_from_options fires at most once.
        self._warned_stale_silent = False
        self._core = Core(_package_construct_args()(args, **kwargs))
        # The configuration this instance was built with, kept so a program can
        # log it without a manifest-file round trip (#1026); see `options`.
        self._options = options
        self._network = Network(core=self._core)
        self.node_id_to_label = {}
        # Run-generation token: incremented on every run(). A Result stamps the
        # generation it was created in; a walk over the live engine from a
        # stale Result (engine re-ran since) raises instead of reading freed
        # memory. The C++ result tree is rebuilt on every run() (design §7).
        self._generation = 0
        # The latest run's Result, held weakly (see `_result`).
        self._result_ref = None

    @property
    def _result(self):
        """The Result of the latest run(), or None before the first run.

        A Result owns its engine: it reads the engine's C++ result tree on
        demand. The engine therefore refers back to it only weakly. A strong
        reference both ways is a cycle that reference counting cannot free, so
        every finished engine, with its network and result tree, would stay in
        memory until a full cyclic collection; a worker running many short runs
        then grows by the size of a network per run (#1465). When the caller has
        already dropped the Result, a new one is built for the same generation:
        the C++ result tree it reads is unchanged until the next run().
        """
        result = None if self._result_ref is None else self._result_ref()
        if result is None and self._generation:
            result = Result(self, generation=self._generation)
            self._result_ref = weakref.ref(result)
        return result

    def __init__(
        self,
        args: str | None = None,
        *,
        options: Options | Mapping[str, Any] | None = None,
        seed: int = _UNSET,
        num_trials: int = _UNSET,
        two_level: bool = _UNSET,
        directed: bool | None = _UNSET,
        markov_time: float = _UNSET,
        **removed: Any,
    ) -> None:
        """Create a new Infomap instance.

        Parameters
        ----------
        args : str, optional
            Raw Infomap arguments to prepend before the rendered options.
        options : Options, mapping, or None, optional
            The configuration. :class:`Options` documents every engine option. A
            keyword below wins over the same option in it.
        seed : int, optional
            Seed of the random number generator (default 123).
        num_trials : int, optional
            Number of independent trials, of which the best is kept (default 1).
        two_level : bool, optional
            Search for a two-level partition instead of a hierarchy (default
            False).
        directed : bool, optional
            Treat links as directed: short for ``flow_model="directed"``.
        markov_time : float, optional
            Scale the link flow: a higher value gives fewer modules (default 1.0).
        """
        reject_removed_keywords("Infomap", removed)
        self._init_from_options(
            args,
            _merge_options(
                options,
                _given(
                    seed=seed,
                    num_trials=num_trials,
                    two_level=two_level,
                    directed=directed,
                    markov_time=markov_time,
                ),
                "init",
            ),
        )

    def run(
        self,
        args: str | None = None,
        initial_partition: dict | None = None,
        *,
        options: Options | Mapping[str, Any] | None = None,
        seed: int = _UNSET,
        num_trials: int = _UNSET,
        two_level: bool = _UNSET,
        directed: bool | None = _UNSET,
        markov_time: float = _UNSET,
        **removed: Any,
    ) -> "Result":
        """Run Infomap.

        The options given here come on top of those :class:`Infomap` was created
        with. A flag that was switched on there stays on for every run.

        Parameters
        ----------
        args : str, optional
            Raw Infomap arguments to prepend before the rendered options.
        initial_partition : dict, optional
            Initial partition to use for this run only. See
            :attr:`initial_partition`.
        options : Options, mapping, or None, optional
            The configuration. :class:`Options` documents every engine option. A
            keyword below wins over the same option in it.
        seed, num_trials, two_level, directed, markov_time : optional
            As for :class:`Infomap`.

        Returns
        -------
        Result
            The result of this run.

        See Also
        --------
        initial_partition
        """
        reject_removed_keywords("run", removed)
        return self._run_from_options(
            args,
            initial_partition,
            _merge_options(
                options,
                _given(
                    seed=seed,
                    num_trials=num_trials,
                    two_level=two_level,
                    directed=directed,
                    markov_time=markov_time,
                ),
                "run",
            ),
        )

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

    # ----------------------------------------
    # Input
    # ----------------------------------------

    def read_file(
        self, filename: str | os.PathLike[str], *, accumulate: bool = True
    ) -> None:
        """Read network data from file.

        Parameters
        ----------
        filename : str or os.PathLike
        accumulate : bool, optional
            If the network data should be accumulated to already added
            nodes and links. Default ``True``.

        Raises
        ------
        NetworkParseError
            If the file cannot be opened or its content cannot be parsed.
        """
        with _engine_log_routing(), _translate_engine_errors(NetworkParseError):
            self._core.readInputData(os.fsdecode(filename), accumulate)

    def add_node(
        self,
        node_id: int,
        name: str | None = None,
        teleportation_weight: float | None = None,
    ) -> None:
        """Add a node.

        See Also
        --------
        set_name
        add_nodes

        Parameters
        ----------
        node_id : int
        name : str, optional
        teleportation_weight : float, optional
            Node weight, used by ``to_nodes`` teleportation and by
            ``use_node_weights_as_flow``. A weight read later from a file for
            the same node replaces it.
        """
        _add_nodes(self._core, [(node_id, name, teleportation_weight)])

    def add_nodes(self, nodes: Any) -> None:
        """Add nodes.

        See Also
        --------
        add_node

        Examples
        --------
        Add nodes

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> im.add_nodes(range(4))


        Add named nodes

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> nodes = (
        ...     (1, "Node 1"),
        ...     (2, "Node 2"),
        ...     (3, "Node 3")
        ... )
        >>> im.add_nodes(nodes)
        >>> im.run().names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}


        Add named nodes with teleportation weights

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> nodes = (
        ...     (1, "Node 1", 0.5),
        ...     (2, "Node 2", 0.2),
        ...     (3, "Node 3", 0.8)
        ... )
        >>> im.add_nodes(nodes)
        >>> im.run().names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}

        Add named nodes using dict

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> nodes = {
        ...     1: "Node 1",
        ...     2: "Node 2",
        ...     3: "Node 3"
        ... }
        >>> im.add_nodes(nodes)
        >>> im.run().names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}


        Add named nodes with teleportation weights using dict

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> nodes = {
        ...     1: ("Node 1", 0.5),
        ...     2: ("Node 2", 0.2),
        ...     3: ("Node 3", 0.8)
        ... }
        >>> im.add_nodes(nodes)
        >>> im.run().names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}


        Parameters
        ----------
        nodes : iterable of tuples or iterable of int or dict
            Iterable of tuples on the form
            ``(node_id, [name], [teleportation_weight])``.
        """
        _add_nodes(self._core, nodes)

    def add_state_node(
        self,
        state_id: int,
        node_id: int,
        name: str | None = None,
        teleportation_weight: float | None = None,
    ) -> None:
        """Add a state node.

        Notes
        -----
        If a physical node with id node_id does not exist, it will be created.
        If you want to name the physical node, use ``set_name``.

        Parameters
        ----------
        state_id : int
        node_id : int
            Id of the physical node the state node should be added to.
        name : str, optional
            Name of the state node itself, as opposed to the physical node.
        teleportation_weight : float, optional
            State node weight, as the third field of a ``*States`` line: used
            by ``to_nodes`` teleportation and by ``use_node_weights_as_flow``.
        """
        _add_state_nodes(self._core, [(state_id, node_id, name, teleportation_weight)])

    def add_state_nodes(self, state_nodes: Any) -> None:
        """Add state nodes.

        See Also
        --------
        add_state_node

        Examples
        --------
        With tuples

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> states = (
        ...     (1, 1),
        ...     (2, 1),
        ...     (3, 2)
        ... )
        >>> im.add_state_nodes(states)


        With dict

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> states = {
        ...     1: 1,
        ...     2: 1,
        ...     3: 2
        ... }
        >>> im.add_state_nodes(states)


        Parameters
        ----------
        state_nodes : iterable of tuples or dict of int: int
            Iterable of tuples of the form ``(state_id, node_id)``,
            ``(state_id, node_id, name)`` or
            ``(state_id, node_id, name, teleportation_weight)``, or dict of
            the form ``{state_id: node_id}``.
        """
        _add_state_nodes(self._core, state_nodes)

    def set_name(self, node_id: int, name: str | None) -> None:
        """Set the name of a node.

        Parameters
        ----------
        node_id : int
        name : str
        """
        _set_names(self._core, [(node_id, name)])

    def set_names(self, names: Any) -> None:
        """Set names to several nodes at once.

        Examples
        --------
        With tuples

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> names = (
        ...     (1, "Node 1"),
        ...     (2, "Node 2")
        ... )
        >>> im.add_link(1, 2)
        >>> im.set_names(names)
        >>> im.run().names
        {1: 'Node 1', 2: 'Node 2'}


        With dict

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> names = {
        ...     1: "Node 1",
        ...     2: "Node 2"
        ... }
        >>> im.add_link(1, 2)
        >>> im.set_names(names)
        >>> im.run().names
        {1: 'Node 1', 2: 'Node 2'}


        See Also
        --------
        set_name, names

        Parameters
        ----------
        names : iterable of tuples or dict of int: str
            Iterable of tuples on the form ``(node_id, name)``
            or dict of the form ``{node_id: name}``.
        """
        _set_names(self._core, names)

    def add_link(self, source_id: int, target_id: int, weight: float = 1.0) -> None:
        """Add a link.

        Notes
        -----
        If the source or target nodes does not exist, they will be created.

        See Also
        --------
        remove_link

        Parameters
        ----------
        source_id : int
        target_id : int
        weight : float, optional
        """
        try:
            self._core.addLink(source_id, target_id, weight)
        except TypeError:
            explained = _link_type_error(
                "link", ((source_id,), (target_id,)), (weight,)
            )
            if explained is None:
                raise
            raise explained from None

    def add_links(self, links: Any) -> None:
        """Add several links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> links = (
        ...     (1, 2),
        ...     (1, 3)
        ... )
        >>> im.add_links(links)
        >>> import numpy as np
        >>> im.add_links(np.array([[2, 3, 1.0], [3, 4, 2.0]]))


        See Also
        --------
        add_link
        remove_link

        Parameters
        ----------
        links : iterable of tuples or numpy.ndarray
            Iterable of tuples of int of the form
            ``(source_id, target_id, [weight])``. NumPy arrays must be
            2-dimensional with 2 or 3 columns, where the first two columns are
            source and target ids and the optional third column is link weight.
        """
        _add_bulk_links(
            links,
            numpy_method=self._core.addLinksFromNumpy2D,
            list_method=self._core.addLinks,
            name="link",
            valid_columns=(2, 3),
            column_description="(source_id, target_id, [weight])",
            valid_lengths=(2, 3),
            unpack=_first_order_unpacker(),
            length_description="2 or 3 values",
            require_32_or_64_bit=True,
        )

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
        return self._core.removeLink(source_id, target_id)

    def remove_links(self, links: Any) -> None:
        """Remove several links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> links = (
        ...     (1, 2),
        ...     (1, 3)
        ... )
        >>> im.add_links(links)
        >>> im.remove_links(links)
        >>> im.num_links
        0


        See Also
        --------
        remove_link

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form ``(source_id, target_id)``
        """
        for link in links:
            self.remove_link(*link)

    def add_multilayer_link(
        self,
        source_multilayer_node: Any,
        target_multilayer_node: Any,
        weight: float = 1.0,
    ) -> None:
        """Add a multilayer link.

        Adds a link between layers in a multilayer network.

        Examples
        --------
        Usage with tuples:

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> source_multilayer_node = (0, 1) # layer_id, node_id
        >>> target_multilayer_node = (1, 2) # layer_id, node_id
        >>> im.add_multilayer_link(source_multilayer_node, target_multilayer_node)


        Usage with MultilayerNode

        >>> from infomap import Infomap, MultilayerNode
        >>> im = Infomap()
        >>> source_multilayer_node = MultilayerNode(layer_id=0, node_id=1)
        >>> target_multilayer_node = MultilayerNode(layer_id=1, node_id=2)
        >>> im.add_multilayer_link(source_multilayer_node, target_multilayer_node)

        Notes
        -----
        This is the full multilayer format that supports both undirected
        and directed links. Infomap will not make any changes to the network.

        Parameters
        ----------
        source_multilayer_node : tuple of int, or MultilayerNode
            If passed a tuple, it should be of the format
            ``(layer_id, node_id)``.
        target_multilayer_node : tuple of int, or MultilayerNode
            If passed a tuple, it should be of the format
            ``(layer_id, node_id)``.
        weight : float, optional

        """
        source_layer_id, source_node_id = source_multilayer_node
        target_layer_id, target_node_id = target_multilayer_node
        self._core.addMultilayerLink(
            source_layer_id, source_node_id, target_layer_id, target_node_id, weight
        )

    def add_multilayer_intra_link(
        self,
        layer_id: int,
        source_node_id: int,
        target_node_id: int,
        weight: float = 1.0,
    ) -> None:
        """Add an intra-layer link.

        Adds a link within a layer in a multilayer network.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> im.add_multilayer_intra_link(1, 1, 2)
        >>> im.add_multilayer_intra_link(1, 2, 3)
        >>> im.add_multilayer_intra_link(2, 1, 3)
        >>> im.add_multilayer_intra_link(2, 3, 4)

        Notes
        -----
        This multilayer format requires a directed network, so if
        the directed flag is not present, it will add all links
        also in their opposite direction to transform the undirected
        input to directed. If no inter-layer links are added, Infomap
        will simulate those by relaxing the random walker's constraint
        to its current layer. The final state network will be generated
        on run, which will clear the temporary data structure that holds
        the provided intra-layer links.

        Parameters
        ----------
        layer_id : int
        source_node_id : int
        target_node_id : int
        weight : float, optional


        """
        self._core.addMultilayerIntraLink(
            layer_id, source_node_id, target_node_id, weight
        )

    def add_multilayer_intra_links(self, links: Any) -> None:
        """Add several intra-layer links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> links = (
        ...     (1, 1, 2),
        ...     (1, 2, 3, 2.0),
        ...     (2, 1, 3),
        ... )
        >>> im.add_multilayer_intra_links(links)

        See Also
        --------
        add_multilayer_intra_link

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form
            ``(layer_id, source_node_id, target_node_id, [weight])``.
            NumPy arrays must be 2-dimensional with 3 or 4 columns.
        """
        _add_bulk_links(
            links,
            numpy_method=self._core.addMultilayerIntraLinksFromNumpy2D,
            list_method=self._core.addMultilayerIntraLinks,
            name="multilayer intra-link",
            valid_columns=(3, 4),
            column_description="(layer_id, source_node_id, target_node_id, [weight])",
            valid_lengths=(3, 4),
            unpack=_flat_multilayer_unpacker(
                ("layer_id", "source_node_id", "target_node_id"),
            ),
            length_description="3 or 4 values",
        )

    def add_multilayer_inter_link(
        self,
        source_layer_id: int,
        node_id: int,
        target_layer_id: int,
        weight: float = 1.0,
    ) -> None:
        """Add an inter-layer link.

        Adds a link between two layers in a multilayer network.
        The link is specified through a shared physical node, but
        that jump will not be recorded so Infomap will spread out
        this link to the next possible steps for the random walker
        in the target layer.


        Notes
        -----
        This multilayer format requires a directed network, so if
        the directed flag is not present, it will add all links
        also in their opposite direction to transform the undirected
        input to directed. If no inter-layer links are added, Infomap
        will simulate these by relaxing the random walker's constraint
        to its current layer. The final state network will be generated
        on run, which will clear the temporary data structure that holds
        the provided inter-layer links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> im.add_multilayer_inter_link(1, 1, 2)
        >>> im.add_multilayer_inter_link(1, 2, 2)
        >>> im.add_multilayer_inter_link(2, 1, 1)
        >>> im.add_multilayer_inter_link(2, 3, 1)

        Parameters
        ----------
        source_layer_id : int
        node_id : int
        target_layer_id : int
        weight : float, optional

        """
        self._core.addMultilayerInterLink(
            source_layer_id, node_id, target_layer_id, weight
        )

    def add_multilayer_inter_links(self, links: Any) -> None:
        """Add several inter-layer links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> links = (
        ...     (1, 1, 2),
        ...     (1, 2, 2, 2.0),
        ...     (2, 3, 1),
        ... )
        >>> im.add_multilayer_inter_links(links)

        See Also
        --------
        add_multilayer_inter_link

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form
            ``(source_layer_id, node_id, target_layer_id, [weight])``.
            NumPy arrays must be 2-dimensional with 3 or 4 columns.
        """
        _add_bulk_links(
            links,
            numpy_method=self._core.addMultilayerInterLinksFromNumpy2D,
            list_method=self._core.addMultilayerInterLinks,
            name="multilayer inter-link",
            valid_columns=(3, 4),
            column_description="(source_layer_id, node_id, target_layer_id, [weight])",
            valid_lengths=(3, 4),
            unpack=_flat_multilayer_unpacker(
                ("source_layer_id", "node_id", "target_layer_id"),
            ),
            length_description="3 or 4 values",
        )

    def add_multilayer_links(self, links: Any) -> None:
        """Add several multilayer links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap()
        >>> links = (
        ...     ((0, 1), (1, 2)),
        ...     ((0, 3), (1, 2))
        ... )
        >>> im.add_multilayer_links(links)


        See Also
        --------
        add_multilayer_link

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form
            ``(source_node, target_node, [weight])``. NumPy arrays must be
            2-dimensional with 4 or 5 columns of the form
            ``(source_layer_id, source_node_id, target_layer_id,
            target_node_id, [weight])``.
        """
        _add_bulk_links(
            links,
            numpy_method=self._core.addMultilayerLinksFromNumpy2D,
            list_method=self._core.addMultilayerLinks,
            name="multilayer link",
            valid_columns=(4, 5),
            column_description=(
                "(source_layer_id, source_node_id, target_layer_id, "
                "target_node_id, [weight])"
            ),
            valid_lengths=(2, 3),
            unpack=_paired_multilayer_unpacker(),
            length_description="2 or 3 values",
        )

    def remove_multilayer_link(self):
        """Unsupported operation kept for interface parity.

        Raises
        ------
        NotImplementedError
            Always; removing multilayer links is not supported by the
            Python API. Rebuild the network without the link instead.
        """
        return self._network.remove_multilayer_link()

    def set_meta_data(self, node_id, meta_category=None):
        """Set integer metadata for one node, or for many at once.

        Examples
        --------

        >>> from infomap import Infomap, Options
        >>> im = Infomap(num_trials=10)
        >>> im.add_links((
        ...     (1, 2), (1, 3), (2, 3),
        ...     (3, 4),
        ...     (4, 5), (4, 6), (5, 6)
        ... ))
        >>> im.set_meta_data({1: 0, 2: 0, 3: 1})
        >>> im.set_meta_data(4, 1)
        >>> im.set_meta_data(5, 0)
        >>> im.set_meta_data(6, 0)
        >>> result = im.run(options=Options(meta_data_rate=0))
        >>> result.num_top_modules
        2
        >>> result = im.run(options=Options(meta_data_rate=2))
        >>> result.num_top_modules
        3


        Parameters
        ----------
        node_id : int or mapping
            A node id, or a ``{node_id: meta_category}`` mapping to assign
            metadata to several nodes in one call, as in
            :meth:`Network.set_meta_data`.
        meta_category : int, optional
            The meta category, when ``node_id`` is a single node id (ignored
            when ``node_id`` is a mapping).
        """
        if meta_category is None and hasattr(node_id, "items"):
            for nid, category in node_id.items():
                self._core.addMetaData(nid, category)
            return
        self._core.addMetaData(node_id, meta_category)

    def add_networkx_graph(
        self,
        g,
        *,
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
        return self._add_networkx_graph_impl(
            g,
            weight=weight,
            node_id=node_id,
            layer_id=layer_id,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )

    def _add_networkx_graph_impl(
        self,
        g,
        weight="weight",
        node_id="node_id",
        layer_id="layer_id",
        multilayer_inter_intra_format=True,
        meta_attribute=None,
    ):
        mapping = _add_networkx_graph(
            self,
            g,
            weight=weight,
            node_id=node_id,
            layer_id=layer_id,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )
        self.node_id_to_label = mapping
        return mapping

    def add_scipy_sparse_matrix(
        self, A, *, directed=False, weighted=True, node_ids=None
    ):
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
        return self._add_scipy_sparse_matrix_impl(
            A, directed=directed, weighted=weighted, node_ids=node_ids
        )

    def _add_scipy_sparse_matrix_impl(
        self, A, directed=False, weighted=True, node_ids=None
    ):
        mapping = _add_scipy_sparse_matrix(
            self,
            A,
            directed=directed,
            weighted=weighted,
            node_ids=node_ids,
        )
        self.node_id_to_label = mapping
        return mapping

    def add_edge_index(
        self,
        edge_index,
        *,
        edge_weight=None,
        num_nodes=None,
        directed=True,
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
            Interpret edges as directed. Default ``True``.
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
        return self._add_edge_index_impl(
            edge_index,
            edge_weight=edge_weight,
            num_nodes=num_nodes,
            directed=directed,
            node_ids=node_ids,
        )

    def _add_edge_index_impl(
        self,
        edge_index,
        edge_weight=None,
        num_nodes=None,
        directed: bool | None = True,
        node_ids=None,
    ):
        mapping = _add_edge_index(
            self,
            edge_index,
            edge_weight=edge_weight,
            num_nodes=num_nodes,
            directed=directed,
            node_ids=node_ids,
        )
        self.node_id_to_label = mapping
        return mapping

    def add_igraph_graph(
        self,
        g,
        *,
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
        return self._add_igraph_graph_impl(
            g,
            edge_weights=edge_weights,
            vertex_weights=vertex_weights,
            node_id=node_id,
            layer_id=layer_id,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )

    def _add_igraph_graph_impl(
        self,
        g,
        edge_weights=None,
        vertex_weights=None,
        node_id="node_id",
        layer_id="layer_id",
        multilayer_inter_intra_format=True,
        meta_attribute=None,
    ):
        mapping = _add_igraph_graph(
            self,
            g,
            edge_weights=edge_weights,
            vertex_weights=vertex_weights,
            node_id=node_id,
            layer_id=layer_id,
            multilayer_inter_intra_format=multilayer_inter_intra_format,
            meta_attribute=meta_attribute,
        )
        self.node_id_to_label = mapping
        return mapping

    # ----------------------------------------
    # Run
    # ----------------------------------------

    @property
    def bipartite_start_id(self):
        """Get or set the bipartite start id.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = Infomap(num_trials=10)
        >>> im.add_node(1, "Left 1")
        >>> im.add_node(2, "Left 2")
        >>> im.bipartite_start_id = 3
        >>> im.add_node(3, "Right 3")
        >>> im.add_node(4, "Right 4")
        >>> im.add_link(1, 3)
        >>> im.add_link(1, 4)
        >>> im.add_link(2, 4)
        >>> result = im.run()
        >>> result.codelength
        0.9183

        Returns
        -------
        int
            The node id where the second node type starts.
        """
        return self._core.network().bipartiteStartId()

    @bipartite_start_id.setter
    def bipartite_start_id(self, start_id):
        self._core.setBipartiteStartId(start_id)

    @property
    def initial_partition(self):
        """Get or set the initial partition.

        This is a initial configuration of nodes into modules where Infomap
        will start the optimizer.

        Examples
        --------

        >>> from infomap import Infomap, Options
        >>> im = Infomap()
        >>> im.add_node(1)
        >>> im.add_node(2)
        >>> im.add_node(3)
        >>> im.add_node(4)
        >>> im.add_link(1, 2)
        >>> im.add_link(1, 3)
        >>> im.add_link(2, 3)
        >>> im.add_link(2, 4)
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
        >>> im = Infomap()
        >>> im.add_multilayer_intra_link(1, 1, 2)
        >>> im.add_multilayer_intra_link(2, 1, 3)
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
        node_ids = self._core.getInitialPartitionNodeIds()
        module_ids = self._core.getInitialPartitionModuleIds()
        layer_ids = self._core.getInitialPartitionLayerIds()
        if layer_ids:
            return {
                (layer_id, node_id): module_id
                for layer_id, node_id, module_id in zip(
                    layer_ids, node_ids, module_ids, strict=True
                )
            }
        return dict(zip(node_ids, module_ids, strict=True))

    @initial_partition.setter
    def initial_partition(self, module_ids):
        apply_initial_partition(self._core, module_ids)

    @contextmanager
    def _initial_partition(self, partition):
        # Internal use only
        # Store the possibly set initial partition
        # and use the new initial partition for one run only.
        old_partition = self.initial_partition
        try:
            self.initial_partition = partition
            yield
        finally:
            self.initial_partition = old_partition

    def _run_from_options(self, args, initial_partition, options):
        # An input adapter may have resolved the flow model from the input
        # itself; render it so it survives this run's argument string.
        options = _with_inferred_flow_model(self._core, options)
        kwargs = options.to_kwargs()
        # engine_emits: whether this instance's engine emits at all. It was
        # baked --silent (or not) at construction and cannot be undone per run,
        # so a non-silent instance makes verbosity_level effective regardless of
        # this run's silent default.
        _warn_inert_output_options(
            options, args, engine_emits=not self._engine_constructed_silent
        )
        if _is_log_routed():
            # Warn once per instance: a run loop would otherwise repeat the
            # same advisory on every call and train the user to ignore it.
            if self._engine_constructed_silent and not self._warned_stale_silent:
                self._warned_stale_silent = True
                warnings.warn(
                    "the 'infomap' logger has handlers, but this Infomap "
                    "instance was created silent before logging was "
                    "configured, so the run emits no log records. Configure "
                    "logging (e.g. infomap.enable_log()) before creating the "
                    "instance.",
                    UserWarning,
                    stacklevel=3,
                )
            kwargs = _apply_engine_log_overrides(kwargs)
        args = _package_construct_args()(args, **kwargs)

        # The run rebuilds the C++ result tree, so the Result of the previous
        # run copies its node tables first and stops walking the engine. It
        # stays this instance's latest Result until the run succeeds.
        retire_previous_result(self)

        # classify=True: the engine reads auxiliary input (cluster_data,
        # meta_data) at run time, so input failures surfacing here become
        # NetworkParseError; everything else is InfomapError.
        if initial_partition is not None:
            with (
                self._initial_partition(initial_partition),
                _engine_log_routing(),
                _translate_engine_errors(classify=True),
            ):
                self._core.run(args)
        else:
            with _engine_log_routing(), _translate_engine_errors(classify=True):
                self._core.run(args)

        # Stamp a fresh Result with a generation of its own (shared helper),
        # held weakly (see `_result`). The C++ result tree is rebuilt on every
        # run(), so any previously returned Result has been stale since this
        # run started: it answers from the node tables it kept, and no longer
        # walks the engine.
        return build_result(self)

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
    def network(self):
        """Get the internal network.

        An escape hatch, not the supported build surface. Build with the
        ``add_*`` and ``remove_*`` methods instead.
        """
        return _with_owner(self._core.network(), self._core)

    @property
    def num_nodes(self):
        """The number of state nodes if we have a higher order network, or the
        number of physical nodes.

        See Also
        --------
        num_physical_nodes

        Returns
        -------
        int
            The number of nodes
        """
        return self.network.numNodes()

    @property
    def num_links(self):
        """The number of links.

        Returns
        -------
        int
            The number of links
        """
        return self.network.numLinks()

    @property
    def num_physical_nodes(self):
        """The number of physical nodes.

        See Also
        --------
        num_nodes

        Returns
        -------
        int
            The number of nodes
        """
        return self.network.numPhysicalNodes()

    def __getattr__(self, name):
        # Only called for a name that is not found
        raise missing_member_error(name)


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
