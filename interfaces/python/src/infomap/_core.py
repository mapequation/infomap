"""The single boundary to the SWIG-compiled Infomap engine.

`Core` is a transparent proxy: it owns the one `InfomapWrapper` instance and
forwards every unknown attribute to it. Every other module in the package talks
to `Core`, never to `InfomapWrapper` directly, so the binding can later be
swapped (nanobind/pybind11) by rewriting only this file.

The two module-level engine functions that are part of the public package
surface (``build_info`` and ``run`` — the ``python -m infomap`` CLI driver) are
re-exported here so the rest of the package reaches them through this single
boundary instead of importing the SWIG layer directly.
"""

from __future__ import annotations

from array import array
from types import SimpleNamespace
from typing import Any

from ._bindings import InfomapIterator as InfomapIterator
from ._bindings import InfomapIteratorPhysical as InfomapIteratorPhysical
from ._bindings import InfomapLeafIterator as InfomapLeafIterator
from ._bindings import InfomapLeafIteratorPhysical as InfomapLeafIteratorPhysical
from ._bindings import InfomapLeafModuleIterator as InfomapLeafModuleIterator
from ._bindings import InfomapWrapper  # the only engine import

# Documented tree-walking iterator/node types returned by ``Infomap.tree`` /
# ``leaf_modules`` and the physical variants (source/api/iterators.rst). They are
# public API, so they're re-exported through this single boundary -- like
# ``build_info``/``run`` above -- for the facade to surface, rather than letting
# any other module import the SWIG layer. The other classes of the bindings
# (InfomapWrapper, FlowData) are deliberately NOT re-exported.
from ._bindings import InfoNode as InfoNode
from ._bindings import Network as _Network

# Engine log-sink hooks, re-exported through this single boundary for
# infomap._logging: install/remove the process-global line sink, and drain
# lines queued by non-GIL-holding threads after an engine call returns. Kept
# under their private (underscore) names so the re-export uses the redundant
# ``_x as _x`` alias a type checker treats as an explicit re-export -- a renamed
# alias reads as an unexported private symbol (pyright reportPrivateImportUsage).
from ._bindings import _drain_log_queue as _drain_log_queue
from ._bindings import _set_log_callback as _set_log_callback
from ._bindings import build_info as build_info  # module-level engine function
from ._bindings import run as run  # module-level engine function (CLI driver)
from .errors import _translate_engine_errors


def _arrays(columns):
    """The columns of an engine table as ``array`` objects of the engine's own C types."""
    return {name: array(*column) for name, column in columns.items()}


class NetworkInput:
    """The engine's network, to add nodes and links to.

    Every method of the C++ network is reached through this. Each run on it has
    an engine (``Core``) of its own.
    """

    def __init__(self, args: str):
        # Argument/config errors ("Unrecognized option: ...", option
        # conflicts) are thrown while the network parses ``args``.
        with _translate_engine_errors():
            self.network = _Network(args)
        # Flow model an input adapter resolved from the input itself (a
        # directed graph object, an explicit ``directed=`` on the matrix and
        # edge-index adapters). Recorded rather than set on the engine: see
        # note_inferred_flow_model.
        self.inferred_flow_model: str | None = None

    def note_inferred_flow_model(self, flow_model: str) -> None:
        """Record a flow model that an input adapter resolved from the input.

        Setting it on the engine directly does not survive a run: options reach
        the engine as a rendered argument string that it re-parses into a fresh
        config, so anything configured outside that string is dropped as soon as
        the string changes -- which any per-run keyword does. The recorded value
        is instead rendered into the arguments of every run
        (``_args_after_input_defaults``).

        Explicit configuration wins. Nothing is recorded for the network of an
        engine that was constructed with a flow model, and the first inference
        wins over a later one so a second adapter call cannot silently change
        the model.
        """
        if self.network.flowModelIsSet() or self.inferred_flow_model is not None:
            return
        self.inferred_flow_model = flow_model

    def __getattr__(self, name: str) -> Any:
        # As in Core
        if name == "network":
            raise AttributeError(name)
        return getattr(self.network, name)


class Core:
    """The engine of one run: its settings, its search and its result."""

    def __init__(self, args: str, network_input: NetworkInput):
        with _translate_engine_errors():
            self._im = InfomapWrapper(args, network_input.network)
        # The engine refers to the network without owning it
        self._network_input = network_input

    def get_node_data(self, level=1, states=False):
        """Single-traversal bulk node data over the result tree.

        Returns parallel columns (``node_id``, ``state_id``, ``module_id``,
        ``flow``, ``depth``, ``layer_id``, ``child_index``,
        ``modular_centrality``) plus the CSR-encoded ragged path (``path_flat``
        + ``path_len``), each an ``array`` of the engine's own C type: a copy
        that is compact, picklable and independent of the engine. The canonical
        bulk-extraction entry point for ``Result``; mirrors the iterator choice
        of the legacy per-node accessors.
        """
        return SimpleNamespace(**_arrays(self._im.nodeColumns(level, states)))

    # A higher-order network has two trees: over its state nodes, and one where
    # those of the same physical node in a module are one node.
    def _have_physical_tree(self, states: bool) -> bool:
        return self._im.haveMemory() and not states

    def iter_tree(self, level: int, states: bool):
        """An iterator over the modules and the leaf nodes."""
        if self._have_physical_tree(states):
            return self._owned(self._im.iterTreePhysical(level))
        return self._owned(self._im.iterTree(level))

    def iter_leaf_nodes(self, level: int, states: bool):
        """An iterator over the leaf nodes."""
        if self._have_physical_tree(states):
            return self._owned(self._im.iterLeafNodesPhysical(level))
        return self._owned(self._im.iterLeafNodes(level))

    def iter_leaf_modules(self):
        """An iterator over the leaf modules."""
        return self._owned(self._im.iterLeafModules())

    def _owned(self, iterator):
        # It walks the tree of this engine, which the next run of the network
        # lets go of.
        iterator._core = self
        return iterator

    def get_link_columns(self, flow=False):
        """The links as ``(source, target, weight)`` columns, or with their flow
        as the third, ordered by source and target id. ``array`` objects, as in
        ``get_node_data``."""
        return tuple(_arrays(self._im.linkColumns(flow)).values())

    def __getattr__(self, name: str) -> Any:
        # Only called for attributes missing on Core itself. Guard against
        # recursion before _im exists (e.g. during unpickling/__new__).
        # The ``Any`` return models the dynamic forwarding proxy honestly: the
        # SWIG instance is untyped, so any forwarded ``core.<x>`` access is Any.
        if name == "_im":
            raise AttributeError(name)
        return getattr(self._im, name)


def _args_after_input_defaults(network_input: Any, args: str | None, **defaults):
    """Put the option values that the input stands for before the run's ``args``.

    Shared by ``Infomap.run`` and ``Network.run``. The values are the flow model
    that an adapter inferred (``NetworkInput.note_inferred_flow_model``) and
    ``defaults``. The engine lets the last value of an option apply, and the
    options of the run are rendered after ``args``, so what the caller sets
    always wins, in ``args`` as well as in an option.
    """
    if network_input.inferred_flow_model is not None:
        defaults["flow_model"] = network_input.inferred_flow_model
    if not defaults:
        return args
    from ._options import _construct_args

    # silent=False renders no flag: whether the run is silent is not for the
    # input to say.
    rendered = _construct_args(silent=False, **defaults).strip()
    return f"{rendered} {args}" if args else rendered


def apply_initial_partition(core: Any, module_ids) -> dict:
    """Set an initial partition on ``core`` for the next run.

    Accepts ``{node_or_state_id: module_id}`` (integers) or, for a multilayer
    network, ``{(layer_id, node_id): module_id}``. Shared by ``Infomap.initial_partition`` and
    ``Network.run`` so the validation/dispatch lives in one place.
    """
    if module_ids is None:
        module_ids = {}
    # Accept any mapping (a dict is the documented form); reject a non-mapping
    # (a list, a scalar) up front with a clear message instead of a raw SWIG
    # TypeError from setInitialPartition.
    if not hasattr(module_ids, "items"):
        raise TypeError(
            "initial_partition must be a mapping of {node_id: module_id} "
            "(or {(layer_id, node_id): module_id} for a multilayer network), "
            f"not {type(module_ids).__name__}."
        )
    if module_ids and any(isinstance(key, tuple) for key in module_ids):
        if not all(isinstance(key, tuple) for key in module_ids):
            raise ValueError(
                "initial_partition keys must be either all integers "
                "(node/state ids) or all (layer_id, node_id) tuples, not mixed"
            )
        if not all(len(key) == 2 for key in module_ids):
            raise ValueError(
                "multilayer initial_partition keys must be (layer_id, node_id) "
                "2-tuples (or MultilayerNode)"
            )
        layer_ids, node_ids, modules = [], [], []
        for (layer_id, node_id), module in module_ids.items():
            layer_ids.append(int(layer_id))
            node_ids.append(int(node_id))
            modules.append(int(module))
        core.setMultilayerInitialPartition(layer_ids, node_ids, modules)
        return dict(zip(zip(layer_ids, node_ids, strict=True), modules, strict=True))
    # First-order path: the engine takes the partition as parallel id arrays.
    # Validate int-castability so a malformed value -- e.g. a {node: (path,)}
    # tuple -- raises a clear error instead of a raw SWIG TypeError.
    node_ids, modules = [], []
    try:
        for node, module in module_ids.items():
            node_ids.append(int(node))
            modules.append(int(module))
    except (TypeError, ValueError) as exc:
        raise TypeError(
            "initial_partition must map integer node/state ids to integer "
            "module ids, e.g. {1: 0, 2: 0, 3: 1}."
        ) from exc
    core.setInitialPartition(node_ids, modules)
    return dict(zip(node_ids, modules, strict=True))
