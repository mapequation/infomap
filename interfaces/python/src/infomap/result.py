"""Immutable :class:`Result` returned by :meth:`Infomap.run`.

Cheap scalar metrics (codelength, module counts, codelength components) are
captured eagerly when ``run()`` returns, so they stay valid forever.

Node-level access comes in two shapes -- mind the difference when you need to
reuse, index, or count the result:

- **Reusable containers**: ``modules()`` / ``multilevel_modules()`` return a
  plain ``dict``, and ``to_dataframe()`` returns a ``pandas.DataFrame``. These
  are materialized lazily on first access by a single C++ traversal
  (``_core.get_node_data``) and cached, so they support ``len()``, indexing, and
  repeated iteration.
- **Fresh iterators**: ``nodes()`` / ``links()`` / ``tree()`` /
  ``leaf_modules()`` each return a one-shot generator. ``for node in
  result.nodes(): ...`` works every call, but the returned object has no
  ``len()`` and cannot be iterated twice or indexed -- wrap it in ``list(...)``
  first if you need a reusable sequence.

The C++ result tree is destroyed and rebuilt on every ``run()``, so the two
shapes part ways when the engine a ``Result`` came from -- an ``Infomap`` or a
``Network`` -- runs again. Right before it does, the ``Result`` copies the
engine's node tables (``_keep``), compactly and without decoding them, so the
containers and ``nodes()`` keep answering from the copy. The walks over the live
engine (``tree()`` / ``leaf_modules()`` / ``links()``, the file writers, the
graph exports) have nothing to walk any more: a run-generation token guards
them, and they raise :class:`StaleResultError` instead of touching freed memory.
The token moves when the run starts, not when it succeeds, because a run that
fails may already have reset the tree. The same holds for a ``Result`` that was
pickled or copied, which carries the node tables but no engine.

Surface conventions: read the run's intrinsic results as **properties** -- the
scalar metrics (``result.codelength``) and the fixed label / per-trial tables
(``result.names``, ``result.state_names``, ``result.codelengths``). Call a
**method** to slice, walk, or convert the partition: either you pass a view
(``result.modules(level=1)``, ``result.nodes(states=True)``,
``result.effective_num_modules(level)``) or you ask for a built structure
(``result.summary()``, ``result.to_dataframe()``). The two canonical levels of
``effective_num_modules`` are also exposed as the ``effective_num_top_modules``
/ ``effective_num_leaf_modules`` properties. Output is byte-identical to the
legacy ``Infomap`` accessors (parity is a gate), with one exception: the default
columns of a higher-order state table (see :meth:`Result.to_dataframe`).
"""

from __future__ import annotations

import copy
import json
import warnings
import weakref
from array import array
from collections.abc import Iterator, Sequence
from dataclasses import dataclass
from numbers import Integral
from operator import itemgetter
from types import SimpleNamespace
from typing import TYPE_CHECKING, Any, Literal, overload

from ._level import resolve_level
from ._optional import require_pandas
from ._options import LEGACY_SURFACE_WARNING, _external_stacklevel
from ._results import (
    _DATAFRAME_COLUMN_ALIASES,
    _DEFAULT_TO_DATAFRAME_COLUMNS,
    _HIGHER_ORDER_MODULES_MESSAGE,
    _counts_as_module,
    _to_dataframe_sort_columns,
    _unknown_dataframe_column_error,
    perplexity,
)
from ._summary import repr_html as _summary_repr_html
from .errors import InfomapError, StaleResultError, _translate_engine_errors
from .io.writers import _ResultWritersMixin

# Legacy Infomap instance-mirror accessor names, mapped to their Result form. A
# caller that learned the pre-Result API -- or hits the method/property flip
# (``im.modules`` is a property, ``result.modules()`` is a method) -- reaches
# for these on a Result; ``__getattr__`` turns the miss into a pointer instead
# of a bare AttributeError. Kept in step with the deprecated members in
# ``_results.py``.
_LEGACY_ACCESSOR_HINTS = {
    "get_modules": "result.modules()",
    "get_multilevel_modules": "result.multilevel_modules()",
    "get_nodes": "result.nodes()",
    "get_tree": "result.tree()",
    "get_links": "result.links()",
    "get_name": "result.names[node_id]",
    "get_names": "result.names",
    "get_state_names": "result.state_names",
    "get_dataframe": "result.to_dataframe()",
    "get_effective_num_modules": "result.effective_num_modules()",
    "flow_links": 'result.links(data="flow")',
    "physical_tree": "result.tree(states=False)",
    "physical_nodes": "result.nodes(states=False)",
}


# Also accept the camelCase SWIG-style spellings (``result.getModules()``) a caller
# may carry over from the low-level C++ core API, mapping each to the same Result
# pointer as its snake_case twin.
_LEGACY_ACCESSOR_HINTS.update(
    {
        "".join(
            part.capitalize() if i else part for i, part in enumerate(name.split("_"))
        ): hint
        for name, hint in list(_LEGACY_ACCESSOR_HINTS.items())
        if name.startswith("get_")
    }
)

if TYPE_CHECKING:
    import igraph  # pyright: ignore[reportMissingImports]  # optional dep, no stubs
    import networkx
    import pandas

    from ._core import (
        InfomapIterator,
        InfomapIteratorPhysical,
        InfomapLeafModuleIterator,
    )
    from ._facade import Infomap

# build_result is internal plumbing shared by Infomap.run and Network.run;
# only the result types are public API.
__all__ = ["Result", "TreeNode"]

# Columns served directly from the NodeData snapshot. "name" and "module_id"
# (the "community" alias) are resolved separately.
_SNAPSHOT_COLUMNS = (
    "node_id",
    "state_id",
    "module_id",
    "flow",
    "depth",
    "layer_id",
    "child_index",
    "modular_centrality",
    "path",
)


# Backwards-compatible alias: the stale-result error predates the public
# taxonomy (infomap.errors) under this private name.
_StaleResultError = StaleResultError

# The engine's own refusal in getMultilevelModules (src/core/InfomapBase.cpp),
# repeated by a Result that answers from its kept node tables.
_HIGHER_ORDER_MULTILEVEL_MODULES_MESSAGE = (
    "Cannot get multilevel modules on higher-order network without states."
)


def _captured_labels(engine: Any) -> dict[int, Any]:
    """Copy the labels an input adapter recorded on ``engine``.

    The adapters record ``{id: label}`` for every node of the input graph, on
    ``node_id_to_label``. When each label is its own id there is nothing to map
    back, and the common case of an integer-labelled graph should not cost a
    dict the size of the network on every ``Result``, so that case is ``{}``.
    """
    mapping = getattr(engine, "node_id_to_label", None)
    if not mapping:
        return {}
    for node_id, label in mapping.items():
        if (
            isinstance(label, bool)
            or not isinstance(label, Integral)
            or label != node_id
        ):
            return dict(mapping)
    return {}


def build_result(engine: Any) -> Result:
    """Bump the engine's run-generation token and return a fresh ``Result``.

    The single place that stamps a ``Result`` with a generation of its own,
    shared by :meth:`Infomap._run_from_options` and :meth:`Network.run`. The
    ``Result`` of the previous run lost the live engine when this run started
    (see :func:`retire_previous_result`).

    The engine only needs the minimal contract a ``Result`` reads: a mutable
    ``_generation`` integer, a ``_core`` handle, and a ``_result_ref`` slot for
    the weak reference to its latest ``Result``.
    """
    engine._generation += 1
    result = Result(engine, generation=engine._generation)
    engine._result_ref = weakref.ref(result)
    return result


def retire_previous_result(engine: Any) -> None:
    """Take the ``Result`` of ``engine``'s latest run off the engine.

    Called by the engine right before it runs again. The run rebuilds the C++
    result tree, so this is the last moment the previous ``Result`` can read its
    node tables; it copies them here (:meth:`Result._keep`). The reference is
    weak, so a ``Result`` nobody holds any more costs nothing.

    Then the generation moves on, which makes that ``Result`` stale before the
    run has done anything. A run can fail, or be interrupted, after it has reset
    the tree, and Python cannot tell whether it had. Waiting for the run to
    succeed would leave the ``Result`` walking whatever tree the failure left
    behind, so it stops walking the engine as soon as a run is under way.
    """
    ref = engine._result_ref
    previous = ref() if ref is not None else None
    if previous is not None:
        previous._keep()
    engine._generation += 1


@dataclass(frozen=True, slots=True, kw_only=True, repr=False)
class TreeNode:
    """A lightweight, immutable view over a single leaf node of a ``Result``.

    Yielded by :meth:`Result.nodes`. A plain Python object: attribute access
    reads from the snapshot data the ``Result`` already materialized, without
    touching the underlying C++ engine, so it stays valid after a re-run.

    Attributes
    ----------
    node_id : int
        The physical node id.
    state_id : int
        The state node id. Equals ``node_id`` for first-order networks.
    module_id : int
        The module id at the depth level the nodes were requested for.
    flow : float
        The node flow (the fraction of flow the node receives).
    depth : int
        The depth of the node in the tree (number of levels below the root;
        equals ``len(path)``).
    layer_id : int
        The layer id for multilayer networks, otherwise ``0``.
    child_index : int
        The zero-based index of the node among its parent module's children.
    modular_centrality : float
        A flow-based centrality score of the node within its parent module.
    path : tuple of int
        The tree path from the root as a tuple of one-based child indices
        (the colon-separated path in tree output files).
    name : str or int
        The physical node name, or ``node_id`` if the node is unnamed.
    state_name : str or int
        The state-node name for higher-order networks, falling back to
        ``name`` when no state name is set.
    label : object
        The node's label in the input graph, whatever its type (see
        :attr:`Result.labels`), or the node's id when the input has no labels
        of its own.
    """

    node_id: int
    state_id: int
    module_id: int
    flow: float
    depth: int
    layer_id: int
    child_index: int
    modular_centrality: float
    path: tuple[int, ...]
    name: str | int
    state_name: str | int
    label: Any

    def __repr__(self) -> str:
        return (
            f"TreeNode(node_id={self.node_id}, module_id={self.module_id}, "
            f"flow={self.flow!r}, path={self.path!r})"
        )


# The engine's NodeData columns and their C types: ``unsigned int`` and
# ``double`` vectors (src/Infomap.h), as ``array`` typecodes.
_NODE_DATA_COLUMNS = {
    "node_id": "I",
    "state_id": "I",
    "module_id": "I",
    "flow": "d",
    "depth": "I",
    "layer_id": "I",
    "child_index": "I",
    "modular_centrality": "d",
    "path_flat": "I",
    "path_len": "I",
}


def _picklable_node_table(node_data) -> SimpleNamespace:
    """Copy the engine's ``NodeData`` into something a pickle can hold.

    A ``Result`` that outlives its run keeps the SWIG ``NodeData`` itself, which
    costs no conversion, but a SWIG object cannot be pickled. The columns go
    into arrays of the same C types: as compact, and read the same way.
    """
    return SimpleNamespace(
        **{
            column: array(typecode, getattr(node_data, column))
            for column, typecode in _NODE_DATA_COLUMNS.items()
        }
    )


def _module_ids(node_data) -> array:
    """Copy the module ids out of a node table.

    A function of the table, not of its column: the column is a view into the
    C++ table, which is freed as soon as nothing references it.
    """
    return array("I", node_data.module_id)


class _Snapshot:
    """Per-(level, states) columns, decoded from one of the engine's node
    tables into Python lists."""

    __slots__ = (
        "child_index",
        "depth",
        "flow",
        "layer_id",
        "modular_centrality",
        "module_id",
        "node_id",
        "path",
        "state_id",
    )

    def __init__(self, node_data) -> None:
        self.node_id = list(node_data.node_id)
        self.state_id = list(node_data.state_id)
        self.module_id = list(node_data.module_id)
        self.flow = list(node_data.flow)
        self.depth = list(node_data.depth)
        self.layer_id = list(node_data.layer_id)
        self.child_index = list(node_data.child_index)
        self.modular_centrality = list(node_data.modular_centrality)
        # Rebuild ragged path tuples from CSR (flat values + per-node lengths).
        path_flat = list(node_data.path_flat)
        path_len = list(node_data.path_len)
        paths = []
        offset = 0
        for length in path_len:
            paths.append(tuple(path_flat[offset : offset + length]))
            offset += length
        self.path = paths

    def at_level(self, module_id) -> _Snapshot:
        """The same nodes with the module ids of another level.

        The level only selects which modules the engine numbers, so every other
        column is the same at every level and is shared, not copied.
        """
        snapshot = _Snapshot.__new__(_Snapshot)
        for column in _Snapshot.__slots__:
            setattr(snapshot, column, getattr(self, column))
        snapshot.module_id = list(module_id)
        return snapshot

    def __len__(self) -> int:
        return len(self.node_id)


class Result(_ResultWritersMixin):
    """Immutable snapshot of an Infomap run.

    Returned by :meth:`Infomap.run` (and the functional :func:`infomap.run`) and
    used to back the legacy on-instance accessors. Holds eager O(1) scalars;
    tree-derived metrics (the ``effective_num_*`` modules) and
    node/dataframe data are materialized lazily.

    Carries the result-artifact file writers (``write_tree``, ``write_clu``,
    ``write_flow_tree``, ...): write the mapequation.org tool files straight
    off the result, whatever built it. The writers read the live engine, so
    they need the ``Result`` of its latest run (see below).

    Read scalars as **properties** and collections as **methods** (with
    defaults):

    Examples
    --------
    Run Infomap and read the partition off the ``Result``:

    >>> from infomap import Infomap
    >>> im = Infomap()
    >>> im.add_links(((1, 2), (1, 3), (2, 3), (4, 5), (4, 6), (5, 6), (3, 4)))
    >>> result = im.run()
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

    Per-node views via :meth:`nodes` (a physical-node default; pass
    ``states=True`` for state nodes):

    >>> for node in sorted(result.nodes(), key=lambda n: n.node_id):
    ...     print(node.node_id, node.module_id, f"{node.flow:.4f}")
    1 1 0.1429
    2 1 0.1429
    3 1 0.2143
    4 2 0.2143
    5 2 0.1429
    6 2 0.1429

    A ``Result`` is a snapshot, not a live handle. Re-running the same
    ``Infomap`` or ``Network`` rebuilds the C++ result tree, and the partition
    of the earlier run stays readable on its ``Result``: the scalars, and
    everything :meth:`modules`, :meth:`multilevel_modules`, :meth:`nodes`,
    :meth:`to_dataframe` and :meth:`effective_num_modules` return. So a sweep
    over one network can collect its results and compare them afterwards:

    >>> first = im.run(seed=1)
    >>> second = im.run(seed=2)
    >>> first.modules() == second.modules()
    True

    What walks the live engine does not survive the re-run: :meth:`tree`,
    :meth:`leaf_modules`, :meth:`links`, the file writers, and the graph
    exports raise :class:`~infomap.StaleResultError` on the earlier ``Result``.
    Call them before the engine runs again.

    A ``Result`` can be pickled and copied, so a worker process can return one.
    The copy carries the partition without the engine, and behaves like the
    ``Result`` of an earlier run:

    >>> import pickle
    >>> restored = pickle.loads(pickle.dumps(second))
    >>> restored.modules() == second.modules()
    True
    >>> restored.codelength == second.codelength
    True

    For a sweep, :meth:`summary` returns the scalar metrics as a dict (one row
    per run, so ``pandas.DataFrame(r.summary() for r in results)`` builds a
    table) and :meth:`to_series` gives the pandas-native row.

    .. versionchanged:: 2.17
       The partition stays readable after the engine re-runs; reading it used
       to raise :class:`~infomap.StaleResultError`. A ``Result`` can be pickled
       and copied.
    """

    __slots__ = (
        "__weakref__",
        "_codelength",
        "_codelengths",
        "_directed",
        "_effective_cache",
        "_elapsed_time",
        "_engine",
        "_entropy_rate",
        "_flow_converged",
        "_flow_error",
        "_flow_iterations",
        "_generation",
        "_have_memory",
        "_index_codelength",
        "_kept",
        "_labels",
        "_meta_codelength",
        "_meta_entropy",
        "_module_codelength",
        "_module_flows",
        "_names",
        "_num_leaf_modules",
        "_num_levels",
        "_num_links",
        "_num_nodes",
        "_num_non_trivial_top_modules",
        "_num_physical_nodes",
        "_num_top_modules",
        "_one_level_codelength",
        "_provenance",
        "_relative_codelength_savings",
        "_snapshots",
        "_state_names",
    )

    def __init__(self, engine: Infomap, *, generation: int) -> None:
        core = engine._core
        object.__setattr__(self, "_engine", engine)
        object.__setattr__(self, "_generation", generation)
        # Names are needed for the "name" column; capture eagerly (cheap dict).
        object.__setattr__(self, "_names", dict(core.getNames()))
        # State-node names ({state_id: name}) for the optional "state_name"
        # column; empty for first-order networks. Captured eagerly alongside the
        # physical names so a Result stays a self-contained snapshot.
        object.__setattr__(self, "_state_names", dict(core.getStateNames()))
        # The input graph's own node labels, of any type. Captured like the
        # names: the engine's mapping is replaced when another graph is added.
        object.__setattr__(self, "_labels", _captured_labels(engine))
        object.__setattr__(self, "_have_memory", core.haveMemory())
        # Captured eagerly so a Result is a stable artifact: exporters read the
        # directedness off the snapshot, not the live engine. Derived from the
        # effective flow model, not the --directed CLI bool, so
        # ``flow_model="directed"`` (and the datasets loaders that bake it)
        # export directed graphs just like ``directed=True`` does. It follows
        # the clustering, like the .ftree and JSON headers: ``undirdir`` has
        # undirected flow but is clustered as directed, so it exports directed.
        object.__setattr__(self, "_directed", not core.isUndirectedClustering())
        # Eager scalar metrics (O(1), no tree traversal).
        object.__setattr__(self, "_codelength", core.codelength())
        object.__setattr__(self, "_num_top_modules", core.numTopModules())
        object.__setattr__(
            self, "_num_non_trivial_top_modules", core.numNonTrivialTopModules()
        )
        object.__setattr__(self, "_num_levels", core.numLevels())
        # Captured eagerly, like the other scalars: the engine's own record of
        # the run -- version, seed, trials, canonical config and fingerprint,
        # input identities -- so the Result stays a self-contained artifact
        # after the engine re-runs (#1026).
        object.__setattr__(self, "_provenance", json.loads(core.provenanceJson()))
        object.__setattr__(self, "_num_nodes", core.network().numNodes())
        object.__setattr__(
            self, "_num_physical_nodes", core.network().numPhysicalNodes()
        )
        object.__setattr__(self, "_num_links", core.network().numLinks())
        # Power-iteration outcome. Flow models that need no power iteration leave
        # these at "converged, zero iterations", so `not result.flow_converged` means
        # a failure in every case rather than "no iteration ran".
        object.__setattr__(self, "_flow_converged", core.network().flowConverged())
        object.__setattr__(self, "_flow_iterations", core.network().flowIterations())
        object.__setattr__(self, "_flow_error", core.network().flowError())
        object.__setattr__(self, "_index_codelength", core.getIndexCodelength())
        object.__setattr__(self, "_module_codelength", core.getModuleCodelength())
        object.__setattr__(self, "_one_level_codelength", core.getOneLevelCodelength())
        object.__setattr__(
            self,
            "_relative_codelength_savings",
            core.getRelativeCodelengthSavings(),
        )
        object.__setattr__(self, "_entropy_rate", core.getEntropyRate())
        object.__setattr__(self, "_meta_codelength", core.getMetaCodelength())
        object.__setattr__(self, "_meta_entropy", core.getMetaCodelength(True))
        object.__setattr__(self, "_codelengths", tuple(core.codelengths()))
        object.__setattr__(self, "_elapsed_time", core.elapsedTime())
        # Tree-derived scalars are captured eagerly while the C++ result tree is
        # fresh (mirroring the legacy Infomap accessors over self._core).
        object.__setattr__(
            self, "_num_leaf_modules", sum(1 for _ in core.iterLeafModules())
        )
        # The effective-number-of-modules metrics each require a full Python-side
        # tree traversal, so they are computed lazily on first access and cached,
        # keyed by depth (see ``_effective_num_modules_cached``). Computing them
        # eagerly here roughly doubled run() wall-clock for callers that never
        # read them.
        object.__setattr__(self, "_effective_cache", {})
        # Lazy node-data cache, keyed as ``_snapshot_key`` says.
        object.__setattr__(self, "_snapshots", {})
        # What ``_keep`` copies out of the engine before it runs again: the
        # node tables, under the same keys, and the flow of every module.
        object.__setattr__(self, "_kept", {})
        object.__setattr__(self, "_module_flows", None)

    @staticmethod
    def _tree_iterator(core, level: int, states: bool):
        """Mirror :meth:`Infomap.get_tree`: physical tree for higher-order
        networks unless ``states`` is requested."""
        if core.haveMemory() and not states:
            return core.iterTreePhysical(level)
        return core.iterTree(level)

    def _effective_num_modules_cached(self, level: int) -> float:
        """Lazily compute and cache the effective number of modules at ``level``.

        Each computation walks the result tree, so it is deferred until first
        access and memoized. Once ``_keep`` has copied the module flows, the
        value comes from the copy: the engine may have no tree of this run left
        to walk.
        """
        cache = self._effective_cache
        if level not in cache:
            if self._module_flows is None:
                self._check_generation()
                cache[level] = self._compute_effective_num_modules(
                    self._engine._core, level
                )
            else:
                cache[level] = self._kept_effective_num_modules(level)
        return cache[level]

    @classmethod
    def _compute_effective_num_modules(cls, core, level: int) -> float:
        """Mirror legacy ``Infomap.get_effective_num_modules`` over ``core``."""
        return perplexity(
            [
                module.flow
                for module in cls._tree_iterator(core, level, False)
                if _counts_as_module(module, level)
            ]
        )

    def _kept_effective_num_modules(self, level: int) -> float:
        """``_compute_effective_num_modules`` over what ``_keep`` copied."""
        # The live walk meets the modules depth first, which is the order of
        # their paths, so the flows add up in the same order and to the same
        # float. The modules counted are those ``_counts_as_module`` takes.
        return perplexity(
            [
                flow
                for _, flow, depth, is_leaf_module in sorted(
                    self._module_flows, key=itemgetter(0)
                )
                if (
                    is_leaf_module
                    if level == -1
                    else depth == level or (is_leaf_module and depth < level)
                )
            ]
        )

    def __setattr__(self, name: str, value: Any) -> None:
        raise AttributeError("Result is immutable")

    def __delattr__(self, name: str) -> None:
        raise AttributeError("Result is immutable")

    def __getattr__(self, name: str):
        # Only reached when normal lookup misses, so it never shadows a real
        # property or method. A legacy Infomap accessor typed on a Result (e.g.
        # ``result.get_modules()``, or ``result.modules`` by muscle memory from
        # the instance where it was a property) becomes a pointer to the Result
        # form; every other miss keeps the standard AttributeError so dunder and
        # duck-typing probes degrade normally.
        hint = _LEGACY_ACCESSOR_HINTS.get(name)
        if hint is not None:
            raise AttributeError(
                f"{name!r} is a legacy Infomap accessor, not a Result member; "
                f"use {hint} instead."
            )
        raise AttributeError(
            f"{type(self).__name__!r} object has no attribute {name!r}"
        )

    def __repr__(self) -> str:
        # The outcome, then what the run assumed: a link list or a file runs
        # undirected with one trial unless told otherwise, and printing the
        # result is where a reader would otherwise never learn that.
        return (
            f"Result(codelength={self._codelength!r}, "
            f"num_top_modules={self._num_top_modules!r}, "
            f"num_levels={self._num_levels!r}, "
            f"flow_model={self.flow_model!r}, "
            f"num_trials={self.num_trials!r}, seed={self.seed!r})"
        )

    def _repr_html_(self) -> str | None:
        """Rich HTML summary for notebooks -- the same card as :class:`Infomap`.

        Rendered from the bound engine while this Result is still the engine's
        current one (``im._result is self``), so the card shows exactly this
        snapshot. Once the engine has been re-run, or for a pickled copy, the
        live result tree the top-module flow strip reads is not this run's, so
        we decline HTML (return ``None``) and let the notebook fall back to the
        concise text ``__repr__``. The eager scalars stay available there.
        """
        if not self._is_live():
            return None
        # The rich card is rendered from the engine's state-card summary, which
        # only the stateful Infomap engine provides. A Network-backed Result
        # (e.g. from infomap.run(datasets.x()) or a prebuilt Network) declines
        # HTML and falls back to the text __repr__ -- which works from the eager
        # scalars -- rather than raising in a notebook.
        if not hasattr(self._engine, "summary"):
            return None
        return _summary_repr_html(self._engine)

    # -- lazy node-data extraction ------------------------------------------

    def _writer_core(self):
        # The writer mixin's core hook: file writers read the live C++ result
        # tree, so they are generation-guarded like every walk over the engine.
        self._check_generation()
        return self._engine._core

    def _is_live(self) -> bool:
        """Whether the engine still holds the result tree of this run."""
        engine = self._engine
        return engine is not None and engine._generation == self._generation

    def _check_generation(self) -> None:
        """Guard live C++ tree access against a re-run of the bound engine."""
        if self._is_live():
            return
        kept = (
            "The partition was kept: the scalars, modules(), "
            "multilevel_modules(), nodes(), to_dataframe() and "
            "effective_num_modules() still answer. tree(), leaf_modules(), "
            "links(), the file writers and the graph exports walk the live "
            "engine."
        )
        if self._engine is None:
            raise StaleResultError(
                "Result without an engine: this Result was pickled or copied, "
                f"which leaves the engine behind. {kept} Call those on the "
                "Result the run returned."
            )
        # Name the engine that actually went stale: a Result can be bound to a
        # Network as well as to an Infomap, and naming the wrong one sends the
        # reader looking for a re-run that never happened. The advice cannot be
        # "use infomap.run()" either -- run(network) re-runs that same network
        # in place and bumps this generation, so it reproduces this error.
        engine = type(self._engine).__name__
        raise StaleResultError(
            f"stale Result: this {engine} was re-run, so the C++ result tree "
            f"this Result read is gone. {kept} Call those before the re-run, or "
            "give each run its own engine, since a Result only goes stale when "
            "the engine it came from is re-run. A re-run that failed counts: "
            "it may have reset the tree before it stopped."
        )

    def _guard_iteration(self, iterator):
        """Wrap a live SWIG iterator so the run generation is re-checked before
        every step, not only when the iterator was acquired.

        ``tree()`` / ``leaf_modules()`` hand back live engine iterators rather
        than materialized snapshots. Without this guard, acquiring one and then
        re-running the engine before consuming it would walk a rebuilt C++ tree;
        instead the first step raises :class:`~infomap.StaleResultError`.
        """
        iterator = iter(iterator)
        while True:
            self._check_generation()
            try:
                item = next(iterator)
            except StopIteration:
                return
            yield item

    def _snapshot_key(self, level: int, states: bool) -> tuple[int, bool]:
        """The node table that answers ``(level, states)``.

        The engine numbers the modules down to ``level``. A level at or below
        the deepest modules numbers them all, and so does a negative one: both
        are the bottom level, ``-1``. A first-order network has one kind of
        node, so ``states`` selects nothing there.
        """
        if level < 0 or level >= self._num_levels - 1:
            level = -1
        return level, bool(states) and self._have_memory

    def _snapshot(self, level: int, states: bool) -> _Snapshot:
        key = self._snapshot_key(level, states)
        snapshot = self._snapshots.get(key)
        if snapshot is None:
            snapshot = self._snapshots[key] = self._read_snapshot(*key)
        return snapshot

    def _read_snapshot(self, level: int, states: bool) -> _Snapshot:
        """Decode the node table for a ``_snapshot_key``: the copy ``_keep``
        made of it, else the live engine's."""
        kept = self._kept.get((level, states))
        if level == -1:
            if kept is None:
                kept = self._live_node_data(level, states)
            return _Snapshot(kept)
        bottom = self._snapshot(-1, states)
        if level == 0:
            # Above the top modules the engine numbers nothing: every node is
            # in module 1, the root.
            return bottom.at_level([1] * len(bottom))
        if kept is None:
            kept = _module_ids(self._live_node_data(level, states))
        return bottom.at_level(kept)

    def _live_node_data(self, level: int, states: bool):
        self._check_generation()
        return self._engine._core.get_node_data(level, states)

    def _keep(self) -> None:
        """Copy the engine's node tables, so this Result outlives its run.

        Runs right before every re-run of an engine whose ``Result`` is still
        held, so it has to be cheap: one C++ traversal per table, kept as the
        engine returned it, and a walk over the modules. Decoding into Python
        objects waits until something reads the data.

        Only the module ids differ between the levels, so the bottom level is
        kept as a whole table and each level above it as a column of ids.
        """
        if self._module_flows is not None or not self._is_live():
            return
        core = self._engine._core
        kept = self._kept
        for states in (False, True) if self._have_memory else (False,):
            kept[-1, states] = core.get_node_data(-1, states)
            for level in range(1, self._num_levels - 1):
                kept[level, states] = _module_ids(core.get_node_data(level, states))
        module_flows = [
            (tuple(module.path), module.flow, module.depth, module.is_leaf_module)
            for module in core.iterModules(-1)
        ]
        object.__setattr__(self, "_module_flows", module_flows)

    def __getstate__(self) -> dict[str, Any]:
        # A pickle (and a copy, which goes through the same protocol) takes
        # the partition and leaves the engine: a SWIG object cannot travel, and
        # a compact table is what a worker process should send back.
        self._keep()
        state = {
            name: getattr(self, name)
            for name in self.__slots__
            if name != "__weakref__"
        }
        state["_engine"] = None
        state["_snapshots"] = {}
        state["_kept"] = {
            key: table
            if isinstance(table, (array, SimpleNamespace))
            else _picklable_node_table(table)
            for key, table in self._kept.items()
        }
        return state

    def __setstate__(self, state: dict[str, Any]) -> None:
        for name, value in state.items():
            object.__setattr__(self, name, value)

    # -- scalar properties (§9) ---------------------------------------------

    @property
    def codelength(self) -> float:
        """The total (hierarchical) codelength."""
        return self._codelength

    @property
    def num_top_modules(self) -> int:
        """The number of top modules in the tree."""
        return self._num_top_modules

    @property
    def num_non_trivial_top_modules(self) -> int:
        """The number of non-trivial top modules (size not 1 or all)."""
        return self._num_non_trivial_top_modules

    @property
    def num_levels(self) -> int:
        """The number of levels in the hierarchical tree, leaves included.

        A two-level result has one module level above the leaves. The module
        levels a reader selects are ``level=1`` (top) through
        ``level=num_levels - 1`` (finest), or ``level=-1`` for the finest.

        On a ragged tree, where some branches end earlier than others, this is
        the depth of the deepest leaf -- the same number the console summary,
        the ``.tree`` header and the JSON output report.

        .. versionchanged:: 2.16
            Counts the deepest branch. It used to follow one arbitrary branch,
            so a ragged tree could report fewer levels here than in the
            engine's own output.
        """
        return self._num_levels

    @property
    def max_depth(self) -> int:
        """Alias of :attr:`num_levels`.

        .. deprecated:: 2.16
            Use :attr:`num_levels`; the tree is described in levels, and
            ``depth`` is a node's distance from the root (:attr:`TreeNode.depth`).
        """
        warnings.warn(
            "Result.max_depth is deprecated and leaves in 3.0; read "
            "result.num_levels instead. (TreeNode.depth keeps its meaning: a "
            "node's distance from the root.)",
            LEGACY_SURFACE_WARNING,
            stacklevel=_external_stacklevel(),
        )
        return self._num_levels

    @property
    def num_nodes(self) -> int:
        """The number of (state) nodes."""
        return self._num_nodes

    @property
    def num_physical_nodes(self) -> int:
        """The number of physical nodes.

        Equals :attr:`num_nodes` for a first-order network; for a higher-order
        (multilayer/memory) network it counts the distinct physical nodes behind
        the state nodes. Captured eagerly, so it stays valid after a re-run.
        """
        return self._num_physical_nodes

    @property
    def num_links(self) -> int:
        """The number of links."""
        return self._num_links

    @property
    def flow_model(self) -> str:
        """The flow model the run used, e.g. ``"undirected"`` or ``"directed"``.

        The effective model, however it was chosen: by ``flow_model``, by the
        ``directed`` shorthand, or by a graph adapter that read it off the
        graph's type (a ``networkx.DiGraph`` runs ``"directed"``). A link list
        or a network file does not choose it: those run ``"undirected"`` unless
        you pass ``directed=True`` or a ``flow_model``, so this is the value to
        check after loading one.

        One input reads ``"directed"`` without being asked to: a multilayer
        network with intra-layer links. The engine expands each of its links to
        both directions and runs the directed model on them, which is the
        undirected multilayer flow. Whether direction was requested shows in
        ``provenance()["args"]``.

        .. versionadded:: 2.17
        """
        return self._provenance["config"]["flow_model"]

    @property
    def num_trials(self) -> int:
        """The number of trials the run made; this result is the best of them.

        ``1`` unless ``num_trials`` was passed. One trial is enough to check
        that a run works, not to trust the partition it found: Infomap is a
        stochastic search. :attr:`codelengths` holds each trial's codelength.

        .. versionadded:: 2.17
        """
        return self._provenance["trials"]

    @property
    def seed(self) -> int:
        """The random seed the run used (``123`` when none was passed).

        .. versionadded:: 2.17
        """
        return self._provenance["seed"]

    @property
    def flow_converged(self) -> bool:
        """Whether the flow calculation's power iteration reached its tolerance.

        ``False`` means the iteration's final error stayed above ``flow_tolerance``,
        so the flow is not the network's stationary distribution and every codelength
        derived from it describes something else. Reaching tolerance on the last
        allowed iteration counts as converged; running out of iterations with the
        error still too large does not.
        The run still completes and writes output, so this is the only way an
        automated consumer can tell (:attr:`flow_error` says by how much).

        ``True`` for flow models that run no power iteration at all -- undirected
        flow, for instance -- so ``not result.flow_converged`` always means a real
        failure. :attr:`flow_iterations` is 0 in that case.

        Examples
        --------
        >>> from infomap import Infomap, Options
        >>> im = Infomap(silent=True)
        >>> im.read_file("ninetriangles.net")
        >>> result = im.run(options=Options(directed=True, max_flow_iterations=2))
        >>> result.flow_converged
        False
        >>> result.flow_iterations
        2
        """
        return self._flow_converged

    @property
    def flow_iterations(self) -> int:
        """Power iterations the flow calculation used, or 0 if it ran none."""
        return self._flow_iterations

    @property
    def flow_error(self) -> float:
        """The power iteration's final error, 0.0 if it ran none.

        Compare against the ``flow_tolerance`` option: an error above it with
        :attr:`flow_converged` false says how far the flow is from stationary.
        """
        return self._flow_error

    @property
    def index_codelength(self) -> float:
        """The two-level index codelength."""
        return self._index_codelength

    @property
    def module_codelength(self) -> float:
        """The total codelength of the modules."""
        return self._module_codelength

    @property
    def one_level_codelength(self) -> float:
        """The one-level codelength."""
        return self._one_level_codelength

    @property
    def relative_codelength_savings(self) -> float:
        """The relative codelength savings ``1 - L / L_1``."""
        return self._relative_codelength_savings

    @property
    def entropy_rate(self) -> float:
        """The entropy rate of the network."""
        return self._entropy_rate

    @property
    def meta_codelength(self) -> float:
        """The meta codelength (meta entropy times metadata rate)."""
        return self._meta_codelength

    @property
    def meta_entropy(self) -> float:
        """The meta entropy (unweighted by the metadata rate)."""
        return self._meta_entropy

    @property
    def codelengths(self) -> tuple:
        """The total (hierarchical) codelength for each trial."""
        return self._codelengths

    @property
    def elapsed_time(self) -> float:
        """The elapsed run time in seconds."""
        return self._elapsed_time

    @property
    def num_leaf_modules(self) -> int:
        """The number of leaf modules (bottom modules containing leaf nodes)."""
        return self._num_leaf_modules

    @property
    def effective_num_top_modules(self) -> float:
        """The flow-weighted effective number of top modules.

        Measured as the perplexity of the top-module flow distribution.
        Unlike the eager scalar properties, this is computed lazily on first
        access (see :meth:`effective_num_modules`).
        """
        return self._effective_num_modules_cached(1)

    @property
    def effective_num_leaf_modules(self) -> float:
        """The flow-weighted effective number of leaf modules.

        Measured as the perplexity of the leaf-module flow distribution.
        Unlike the eager scalar properties, this is computed lazily on first
        access (see :meth:`effective_num_modules`).
        """
        return self._effective_num_modules_cached(-1)

    @property
    def have_memory(self) -> bool:
        """True for multilayer and memory networks."""
        return self._have_memory

    @property
    def names(self) -> dict[int, str]:
        """All node names, as ``{node_id: name}``.

        A name is a string: a ``*Vertices`` name from a network file, a name
        given to ``add_node``, the ``"name"`` attribute of a graph node, or the
        node's label when a graph labels its nodes with strings. A node without
        one has no entry, so this is empty for a graph labelled with integers.

        Names do not identify the input's nodes in general: a graph labelled
        with tuples, floats or negative integers has no names, and its nodes
        get new integer ids. To read a result in the input's own labels, use
        :attr:`labels` or ``modules(labels=True)``.

        Returns a copy; mutating it does not affect the :class:`Result`.
        """
        return dict(self._names)

    @property
    def labels(self) -> dict[int, Any]:
        """The input graph's own node labels, as ``{node_id: label}``.

        A graph can label its nodes with any hashable object -- strings,
        tuples, floats, negative integers -- and the engine gives each node an
        integer id. This maps every such id back to the label object itself,
        whatever its type; :attr:`names` holds strings only.

        Empty when the ids are the labels: a graph labelled with integer ids,
        a network file, link tuples, or a :class:`Network` built with the
        ``add_*`` verbs. ``result.labels.get(node_id, node_id)`` therefore
        gives the label in every case, and the label-keyed readers apply it
        for you: ``modules(labels=True)``, ``multilevel_modules(labels=True)``,
        the ``"label"`` column of :meth:`to_dataframe`, and
        :attr:`TreeNode.label`.

        The nodes of a state or multilayer graph are its state nodes. For such
        an input the keys are state ids, and the labels apply to the
        ``states=True`` readers.

        Returns a copy; mutating it does not affect the :class:`Result`.

        .. versionadded:: 2.17

        Examples
        --------
        >>> import infomap
        >>> import networkx as nx
        >>> graph = nx.Graph([((0, 0), (0, 1)), ((0, 1), (1, 1)), ((1, 1), (0, 0))])
        >>> result = infomap.run(graph, seed=123)
        >>> result.labels
        {0: (0, 0), 1: (0, 1), 2: (1, 1)}
        >>> sorted(result.modules(labels=True).items())
        [((0, 0), 1), ((0, 1), 1), ((1, 1), 1)]
        """
        return dict(self._labels)

    @property
    def state_names(self) -> dict[int, str]:
        """All state-node names, as ``{state_id: name}``.

        Returns a copy; mutating it does not affect the :class:`Result`.

        Populated for higher-order (state/memory) networks whose ``*States``
        section names the state nodes; empty otherwise. Physical node names are
        available separately via :attr:`names`.
        """
        return dict(self._state_names)

    # -- collection accessors (§9: methods with defaults) -------------------

    @overload
    def modules(
        self,
        level: int | None = None,
        *,
        states: bool = False,
        names: Literal[False] = False,
        labels: Literal[False] = False,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> dict[int, int]: ...

    @overload
    def modules(
        self,
        level: int | None = None,
        *,
        states: bool = False,
        names: Literal[True],
        labels: Literal[False] = False,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> dict[str | int, int]: ...

    @overload
    def modules(
        self,
        level: int | None = None,
        *,
        states: bool = False,
        names: Literal[False] = False,
        labels: bool,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> dict[Any, int]: ...

    def modules(
        self,
        level: int | None = None,
        *,
        states: bool = False,
        names: bool = False,
        labels: bool = False,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> dict[Any, int]:
        """Map ``node_id`` (or ``state_id`` when ``states``) to ``module_id``.

        Equivalent to the legacy ``Infomap.get_modules(depth_level, states)``:
        for a higher-order (multilayer/memory) network, requesting physical-node
        modules without ``states`` is ambiguous and raises, mirroring the C++
        ``getModules`` guard.

        Parameters
        ----------
        level : int, optional
            The level in the hierarchical tree of the reported module ids.
            ``1`` (default) is the top (coarsest) level; ``-1`` the bottom
            (finest) level.
        states : bool, optional
            Key the mapping by ``state_id`` when ``True``, by ``node_id``
            when ``False`` (the default).
        names : bool, optional
            Key the mapping by node name instead of ``node_id``: the labels of
            a graph with string labels, or the names of named links. A node
            without a name keeps its ``node_id`` as key, as in :attr:`names`
            and the ``name`` column of :meth:`to_dataframe`. Default ``False``.

            .. versionadded:: 2.17
        labels : bool, optional
            Key the mapping by the input graph's own node labels instead of
            the ids (see :attr:`labels`). A node without a label of its own
            keeps its id, so this is always safe to pass. Not together with
            ``names``. Default ``False``.

            .. versionadded:: 2.17
        depth : int, optional
            .. deprecated:: 2.16
                Alias of ``level``; leaves in 3.0. (:attr:`TreeNode.depth` is
                a node's distance from the root, a different quantity.)
        depth_level : int, optional
            .. deprecated:: 2.16
                Alias of ``level`` (the pre-redesign spelling); leaves in 3.0.

        Returns
        -------
        dict of int to int
            ``{node_or_state_id: module_id}`` for every leaf node, or
            ``{name: module_id}`` with ``names=True``, or
            ``{label: module_id}`` with ``labels=True``.

        Raises
        ------
        InfomapError
            For a higher-order network when ``states`` is ``False``, or when
            ``labels`` is ``True`` and two nodes would share a key.
        ValueError
            For ``names=True`` together with ``states=True``, or on a
            higher-order network: a name belongs to a physical node, which
            several state nodes share. Read :meth:`to_dataframe` with
            ``states=True`` for the state-level table, names included. Also
            for ``names=True`` together with ``labels=True``.

        Examples
        --------
        The ids of named nodes are internal; ``names=True`` keys the mapping
        by the names the input carried:

        >>> import infomap
        >>> result = infomap.run([("a", "b"), ("b", "c"), ("c", "a")])
        >>> sorted(result.modules().items())
        [(0, 1), (1, 1), (2, 1)]
        >>> sorted(result.modules(names=True).items())
        [('a', 1), ('b', 1), ('c', 1)]

        See Also
        --------
        multilevel_modules : Module ids for every level at once.
        tree : Walk the full hierarchical tree.
        """
        # Resolve the selector first, so a conflicting pair of spellings is the
        # documented ValueError on every reader, higher-order input included.
        resolved = resolve_level("modules", level, depth, depth_level)
        if names and labels:
            raise ValueError(
                "modules() takes names=True or labels=True, not both: names are "
                "the string names of the nodes, labels the input graph's own "
                "node labels."
            )
        if names and states:
            raise ValueError(
                "modules(names=True) keys by physical node name, which several "
                "state nodes share; it cannot be combined with states=True. "
                "Use result.to_dataframe(states=True) for the state-level "
                "table with names."
            )
        if names and self._have_memory:
            # Ahead of the states message below: that one sends the reader to
            # states=True, which names=True then refuses.
            raise ValueError(
                "modules(names=True) keys by physical node name, but in a "
                "higher-order (multilayer or memory) result one physical node "
                "can be in several modules. Use "
                "result.to_dataframe(states=True) for the state-level table, "
                "which carries each row's name."
            )
        if self._have_memory and not states:
            # InfomapError (not ValueError) on purpose, and the exact message is
            # shared with the legacy Infomap.get_modules path (_results.py) so
            # both surfaces are byte-identical -- parity tests pin type and text.
            raise InfomapError(_HIGHER_ORDER_MODULES_MESSAGE)
        snapshot = self._snapshot(resolved, states)
        if labels:
            return self._keyed_by_label(
                self._row_labels(snapshot, states), snapshot.module_id
            )
        ids = snapshot.state_id if states else snapshot.node_id
        if names:
            node_names = self._names
            return {
                node_names.get(node_id, node_id): module_id
                for node_id, module_id in zip(ids, snapshot.module_id, strict=True)
            }
        return dict(zip(ids, snapshot.module_id, strict=True))

    def _row_labels(self, snapshot: _Snapshot, states: bool) -> list[Any]:
        """The input graph's label for each row, or the row's id where the
        node has none.

        The labels belong to the nodes of the input graph, which the adapters
        key by the id the engine reads them under: the node id of an ordinary
        network, the state id of a state or multilayer graph. The physical
        nodes of a higher-order network are not nodes of the graph, so they
        keep their ids.
        """
        ids = snapshot.state_id if states else snapshot.node_id
        labels = self._labels
        if not labels or (self._have_memory and not states):
            return list(ids)
        return [labels.get(node_id, node_id) for node_id in ids]

    @staticmethod
    def _keyed_by_label(keys: Sequence[Any], values: Sequence[Any]) -> dict[Any, Any]:
        keyed = dict(zip(keys, values, strict=True))
        if len(keyed) != len(keys):
            # A node without a label keeps its id, which can equal another
            # node's label: a multilayer run can add state nodes the graph
            # never had. Dropping one of the two silently is the failure this
            # reader exists to prevent.
            raise InfomapError(
                f"Cannot key the result by label: {len(keys) - len(keyed)} of "
                f"{len(keys)} nodes share a key with another node, because a "
                "node without a label of its own keeps its id. Read the ids "
                "instead and map them yourself with result.labels."
            )
        return keyed

    def nodes(
        self,
        level: int | None = None,
        *,
        states: bool = False,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> Iterator[TreeNode]:
        """Iterate leaf :class:`TreeNode` views, depth first from the root.

        Parameters
        ----------
        level : int, optional
            The module level reported by ``node.module_id``. ``1`` (default)
            is the top (coarsest) level; ``-1`` the bottom (finest).
        states : bool, optional
            Iterate state nodes when ``True``. When ``False`` (the default),
            iterate physical nodes, merging state nodes with the same
            ``node_id`` if they are in the same module; the same physical
            node may then appear on different paths in the tree.
        depth : int, optional
            .. deprecated:: 2.16
                Alias of ``level``; leaves in 3.0. Not the yielded
                ``node.depth``, which is the node's distance from the root.
        depth_level : int, optional
            .. deprecated:: 2.16
                Alias of ``level`` (the pre-redesign spelling); leaves in 3.0.

        Returns
        -------
        iterator of TreeNode
            An immutable snapshot view per leaf node. Materialized when the
            first node is pulled, so an iterator acquired before the bound
            engine re-runs raises the stale-result error on iteration, as
            :meth:`tree` does.
        """
        # Not a generator function: the selector is resolved -- and a
        # deprecated spelling announced, at the caller's line -- when nodes()
        # is called, not when the first node is pulled. The snapshot itself is
        # taken lazily so the generation guard still fires on iteration.
        resolved = resolve_level("nodes", level, depth, depth_level)
        return self._iter_tree_nodes(resolved, states)

    def _iter_tree_nodes(self, level: int, states: bool) -> Iterator[TreeNode]:
        snapshot = self._snapshot(level, states)
        names = self._names
        state_names = self._state_names
        labels = self._row_labels(snapshot, states)
        for i in range(len(snapshot)):
            node_id = snapshot.node_id[i]
            name = names.get(node_id, node_id)
            yield TreeNode(
                node_id=node_id,
                state_id=snapshot.state_id[i],
                module_id=snapshot.module_id[i],
                flow=snapshot.flow[i],
                depth=snapshot.depth[i],
                layer_id=snapshot.layer_id[i],
                child_index=snapshot.child_index[i],
                modular_centrality=snapshot.modular_centrality[i],
                path=snapshot.path[i],
                name=name,
                state_name=state_names.get(snapshot.state_id[i]) or name,
                label=labels[i],
            )

    def tree(
        self,
        level: int | None = None,
        *,
        states: bool = False,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> Iterator[InfomapIterator | InfomapIteratorPhysical]:
        """Iterate the hierarchical tree, modules and leaf nodes alike, depth
        first from the root.

        Equivalent to the legacy ``Infomap.get_tree(depth_level, states)``.
        For a higher-order (multilayer/memory) network the physical tree is used
        unless ``states`` is requested, mirroring the legacy semantics.

        Parameters
        ----------
        level : int, optional
            The module level reported by ``iterator.module_id``. ``1``
            (default) is the top (coarsest) level; ``-1`` the bottom (finest).
        states : bool, optional
            Iterate over state nodes when ``True``, physical nodes when
            ``False`` (the default).
        depth : int, optional
            .. deprecated:: 2.16
                Alias of ``level``; leaves in 3.0.
        depth_level : int, optional
            .. deprecated:: 2.16
                Alias of ``level`` (the pre-redesign spelling); leaves in 3.0.

        Returns
        -------
        generator
            Yields each node in the tree (the live ``InfomapIterator`` /
            ``InfomapIteratorPhysical`` positions), depth first from the root.
            The iterator is generation-guarded: consuming it after the bound
            engine re-runs raises instead of walking a rebuilt C++ tree.
        """
        resolved = resolve_level("tree", level, depth, depth_level)
        self._check_generation()
        return self._guard_iteration(
            self._tree_iterator(self._engine._core, resolved, states)
        )

    @overload
    def multilevel_modules(
        self, *, states: bool = False, labels: Literal[False] = False
    ) -> dict[int, tuple[int, ...]]: ...

    @overload
    def multilevel_modules(
        self, *, states: bool = False, labels: bool
    ) -> dict[Any, tuple[int, ...]]: ...

    def multilevel_modules(
        self, *, states: bool = False, labels: bool = False
    ) -> dict[Any, tuple[int, ...]]:
        """Map each node to its module on every level, from the top down.

        Read the tuples column by column: the first entries give the partition
        at the top level, the second entries the partition one level down, and
        so on. Module ids are numbered per level, so the same id can mean
        different modules on different levels.

        For example, this tree has a top module 2 with no submodules::

            root
            ├── 1
            │   ├── 1:1   nodes a, b
            │   └── 1:2   nodes c, d
            └── 2         nodes e, f

        and gives::

            {a: (1, 1), b: (1, 1), c: (1, 2), d: (1, 2), e: (2, 3), f: (2, 3)}

        The top level is {a, b, c, d} and {e, f}; the level below is {a, b},
        {c, d} and {e, f}.

        Equivalent to the legacy ``Infomap.get_multilevel_modules(states)``.

        Notes
        -----
        The tuples are not tree paths. All tuples have the same length, so a
        module without submodules appears again on each lower level, under
        that level's id: ``e`` gets ``(2, 3)`` although its tree path is
        ``(2,)``. For tree paths, read ``node.path`` from :meth:`nodes`.

        Parameters
        ----------
        states : bool, optional
            Key the mapping by ``state_id`` when ``True``, by ``node_id``
            when ``False`` (the default).
        labels : bool, optional
            Key the mapping by the input graph's own node labels instead of
            the ids, as in :meth:`modules`. Default ``False``.

            .. versionadded:: 2.17

        Returns
        -------
        dict of int to tuple of int
            One tuple per node, all of the same length: one module id per
            level, top level first. Keyed by label when ``labels`` is
            ``True``.

        See Also
        --------
        modules : The partition at a single level.
        nodes : Leaf nodes with their tree ``path``.
        """
        if self._module_flows is None:
            self._check_generation()
            with _translate_engine_errors():
                modules = self._engine._core.getMultilevelModules(states)
        else:
            modules = self._kept_multilevel_modules(states)
        if not labels:
            return modules
        # The engine refuses the physical view of a higher-order network above,
        # so the keys here are the ids the labels are recorded under.
        graph_labels = self._labels
        return self._keyed_by_label(
            [graph_labels.get(node_id, node_id) for node_id in modules],
            list(modules.values()),
        )

    def _kept_multilevel_modules(self, states: bool) -> dict[int, tuple[int, ...]]:
        """The engine's ``getMultilevelModules`` over the kept node tables:
        each node's module id on every module level, top level first, with the
        nodes in id order."""
        if self._have_memory and not states:
            raise InfomapError(_HIGHER_ORDER_MULTILEVEL_MODULES_MESSAGE)
        levels = [
            self._snapshot(level, True).module_id
            for level in range(1, self._num_levels)
        ]
        if not levels:
            return {}
        nodes = self._snapshot(-1, True)
        ids = nodes.state_id if states else nodes.node_id
        return dict(sorted(zip(ids, zip(*levels, strict=True), strict=True)))

    def leaf_modules(self) -> Iterator[InfomapLeafModuleIterator]:
        """Iterate the leaf modules (bottom modules containing leaf nodes),
        depth first from the root.

        Equivalent to the legacy ``Infomap.leaf_modules`` iterator.

        Returns
        -------
        generator
            Yields each leaf module (the live ``InfomapLeafModuleIterator``
            positions). The iterator is generation-guarded: consuming it after
            the bound engine re-runs raises instead of walking a rebuilt tree.
        """
        self._check_generation()
        return self._guard_iteration(self._engine._core.iterLeafModules())

    def links(self, data: str = "weight") -> Iterator[tuple[int, int, float]]:
        """Iterate the partitioned links with their weight or flow.

        Equivalent to the legacy ``Infomap.get_links(data)``. The sources and
        targets are state ids for a state or multilayer network.

        Parameters
        ----------
        data : str, optional
            The kind of value to return, one of ``"weight"`` or ``"flow"``.
            Default ``"weight"``.

        Returns
        -------
        generator of (int, int, float)
            ``(source, target, weight_or_flow)`` tuples. The generator is
            generation-guarded like :meth:`tree`: consuming it after the bound
            engine re-runs raises instead of reading the rebuilt engine.
        """
        if data not in ("weight", "flow"):
            raise ValueError('data must be one of "weight" or "flow"')
        self._check_generation()
        flow = data != "weight"

        def _link_items():
            for (source, target), value in self._engine._core.getLinks(flow).items():
                yield (source, target, value)

        return self._guard_iteration(_link_items())

    def effective_num_modules(
        self,
        level: int | None = None,
        *,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> float:
        """Return the flow-weighted effective number of modules at ``level``.

        Measured as the perplexity of the module flow distribution. The modules
        are those of :meth:`modules` at ``level``: on a tree whose branches end
        at different depths, a leaf module that ends above ``level`` counts as
        itself. Equivalent to the legacy
        ``Infomap.get_effective_num_modules(depth_level)``.

        Parameters
        ----------
        level : int, optional
            The module level. ``1`` (default) is the top (coarsest) level;
            ``-1`` the bottom (leaf-module) level.
        depth : int, optional
            .. deprecated:: 2.16
                Alias of ``level``; leaves in 3.0.
        depth_level : int, optional
            .. deprecated:: 2.16
                Alias of ``level`` (the pre-redesign spelling); leaves in 3.0.
        """
        return self._effective_num_modules_cached(
            resolve_level("effective_num_modules", level, depth, depth_level)
        )

    def provenance(self) -> dict[str, Any]:
        """What a reader needs to reproduce this run, as a plain ``dict``.

        The engine's own record of the run, read programmatically -- so a run
        can be logged from a running program without a manifest-file round trip
        (#1026). The published artifacts carry *parts* of it: the ``.tree`` /
        ``.ftree`` / ``.clu`` headers and the JSON tree stamp the fingerprints
        (and the input size), but only ``--manifest-json`` and this method carry
        the canonical config and the input paths. Keys:

        - ``version``: the engine version, e.g. ``"v2.16.0"``.
        - ``args``: the raw argument string the engine was configured with.
        - ``seed``: the effective base seed (the default when none was given),
          ``trialOffset``, and ``trials`` of ``numTrials``.
        - ``config``: the canonical configuration the run used, one entry per
          algorithm-affecting option, and ``configFingerprint``, its hash --
          the same fingerprint ``--print-config-fingerprint`` prints. Its
          ``flow_model`` is the effective flow model (also :attr:`flow_model`).
          Its ``directed`` records only whether the ``directed`` shorthand was
          passed, so it is ``False`` next to ``flow_model: "directed"`` when the
          model was chosen any other way -- read the direction off
          ``flow_model``.
        - ``input``, ``clusterData``, ``metaData``: ``{path, size, mtime,
          hash}`` for each file the run read, where ``hash`` covers the whole
          content, or ``None`` when no file is known -- a network built in
          memory has no input identity, and an option not used has none.

        Returns a copy; mutating it does not affect the :class:`Result`.

        .. versionadded:: 2.16

        Examples
        --------
        >>> import infomap
        >>> result = infomap.run([(1, 2), (2, 3), (3, 1)], seed=7)
        >>> record = result.provenance()
        >>> record["seed"], len(record["configFingerprint"])
        (7, 16)
        >>> record["input"] is None  # built in memory, so no file to identify
        True
        """
        return copy.deepcopy(self._provenance)

    def summary(self) -> dict[str, Any]:
        """Return the result's scalar metrics as a plain ``dict``.

        A one-row-per-run record for collecting a sweep into a table: write
        the loop as you normally would and drop each summary into pandas,
        adding your own swept-parameter columns alongside::

            records = []
            for markov_time in (0.5, 1.0, 2.0):
                result = infomap.run(graph, markov_time=markov_time, seed=123)
                records.append({"markov_time": markov_time, **result.summary()})
            df = pandas.DataFrame(records)

        The keys match the scalar :class:`Result` property names, so each
        column reads the same as the attribute you would read off a single
        result (``df["codelength"]`` mirrors ``result.codelength``).

        This is distinct from :meth:`Infomap.summary`. That method describes the
        stateful *instance* -- network counts and run ``status``, available even
        before a run -- and keys its module counts with the shorter card names
        (``top_modules``, ``levels``). ``Result.summary`` reports only a finished
        run's result metrics, keyed by the ``Result`` property names
        (``num_top_modules``, ``num_levels``); it is the shape to collect into a
        sweep table.

        A curated set of the eagerly captured O(1) scalars is included, so
        ``summary`` is cheap and stays valid for the life of the ``Result``: it
        never walks the tree and never raises
        :class:`~infomap.StaleResultError`, even after the bound engine has
        re-run. The tree-derived ``effective_num_*`` metrics and the per-trial
        :attr:`codelengths` are intentionally left out (read them off their
        properties when needed). A few eager scalars are also omitted to keep
        the row focused on the common case -- add them yourself when a sweep
        needs them: ``meta_codelength`` / ``meta_entropy`` (metadata runs),
        ``num_physical_nodes`` and ``have_memory`` (higher-order networks).

        Returns
        -------
        dict
            ``{metric_name: value}`` for the scalar result metrics.

        See Also
        --------
        to_series : the same record as a :class:`pandas.Series`.
        to_dataframe : the per-node table for a single result.
        Infomap.summary : the stateful instance's state card (different keys).

        Examples
        --------
        >>> import infomap
        >>> result = infomap.run(infomap.datasets.two_triangles(), seed=123)
        >>> summary = result.summary()
        >>> summary["num_top_modules"]
        2
        >>> summary["codelength"] == result.codelength
        True
        >>> "num_levels" in summary
        True
        """
        return {
            "codelength": self._codelength,
            "num_top_modules": self._num_top_modules,
            "num_non_trivial_top_modules": self._num_non_trivial_top_modules,
            "num_leaf_modules": self._num_leaf_modules,
            "num_levels": self._num_levels,
            "relative_codelength_savings": self._relative_codelength_savings,
            "index_codelength": self._index_codelength,
            "module_codelength": self._module_codelength,
            "one_level_codelength": self._one_level_codelength,
            "entropy_rate": self._entropy_rate,
            "num_nodes": self._num_nodes,
            "num_links": self._num_links,
            "elapsed_time": self._elapsed_time,
        }

    def to_series(self) -> pandas.Series:
        """Return the result's scalar metrics as a :class:`pandas.Series`.

        The pandas-native form of :meth:`summary`: a one-row record indexed by
        metric name, so a sweep collects into one row per run with

        ::

            pandas.DataFrame([result.to_series() for result in results])

        Like :meth:`summary`, this reads only the eager scalars, so it stays
        valid after the bound engine re-runs.

        Returns
        -------
        pandas.Series
            The :meth:`summary` mapping as a Series indexed by metric name.

        Raises
        ------
        ImportError
            If pandas is not installed. Install it with
            ``python -m pip install "infomap[pandas]"``.

        See Also
        --------
        summary : the same record as a plain ``dict``.
        to_dataframe : the per-node table for a single result.
        """
        pandas = require_pandas("the Series accessor")
        return pandas.Series(self.summary())

    def to_dataframe(
        self,
        columns: Sequence[str] | None = None,
        *,
        states: bool = False,
        level: int | None = None,
        index: str | bool | None = None,
        sort: bool | str | Sequence[str] = False,
        depth: int | None = None,
        depth_level: int | None = None,
    ) -> pandas.DataFrame:
        """Return a pandas DataFrame of the leaf nodes.

        Parameters
        ----------
        columns : sequence of str, optional
            Columns to include. ``"community"`` is accepted as an alias for
            ``"module_id"``. ``"name"`` resolves the physical node name
            (falling back to the integer ``node_id``); the opt-in
            ``"state_name"`` resolves the per-state-node name for a
            higher-order network (falling back to the physical name, then
            ``node_id``); see :attr:`state_names`. The opt-in ``"label"``
            holds the node's label in the input graph, whatever its type
            (falling back to the id); see :attr:`labels`. Default
            ``["node_id", "module_id", "flow", "path", "name"]``. The state
            table of a higher-order network (``states=True``) adds
            ``"state_id"`` to the default, and ``"layer_id"`` for a multilayer
            network: several of its rows share one ``node_id``, and these
            columns tell them apart.

            .. versionchanged:: 2.17
                The default state table of a higher-order network names its
                rows with ``"state_id"`` (and ``"layer_id"``). It used to
                return the five first-order columns, in which the states of
                one physical node were indistinguishable.
        states : bool, optional
            Use state nodes when ``True`` and physical nodes when ``False``
            (the default). The two differ for a higher-order (multilayer or
            memory) network only.
        level : int, optional
            The module level reported by ``module_id``, as in
            :meth:`modules`. ``1`` (default) is the top (coarsest) level;
            ``-1`` the bottom (finest).
        index : str, bool, or None, optional
            Column to set as the DataFrame index. Use ``False`` or ``None``
            (the default) to keep the default RangeIndex.
        sort : bool, str, or sequence of str, optional
            Sort by one or more columns. Use ``True`` to sort by
            ``["module_id", "node_id"]`` when available. Default ``False``.
        depth : int, optional
            .. deprecated:: 2.16
                Alias of ``level``; leaves in 3.0. (The ``"depth"`` column is
                a node's distance from the root, a different quantity.)
        depth_level : int, optional
            .. deprecated:: 2.15
                Alias of ``level``; leaves in 3.0.

        Returns
        -------
        pandas.DataFrame
            One row per leaf node, with the requested columns.

        Raises
        ------
        ImportError
            If pandas is not installed.
        ValueError
            If an unknown column is requested, or if ``level`` and one of its
            aliases are given conflicting values.
        """
        # The selector first, as on every other reader: a conflicting pair of
        # spellings is a ValueError (and a deprecated one is announced) whether
        # or not pandas is installed.
        resolved_level = resolve_level("to_dataframe", level, depth, depth_level)
        pandas = require_pandas("the DataFrame accessors")

        snapshot = self._snapshot(resolved_level, states)
        names = self._names

        if columns is None:
            columns = _DEFAULT_TO_DATAFRAME_COLUMNS
            if states and self._have_memory:
                # A row is a state node here, and several share one node_id;
                # without its own id (and layer) a row cannot be told from its
                # siblings. A memory network keeps every state in layer 0.
                columns = (*columns, "state_id")
                if any(snapshot.layer_id):
                    columns = (*columns, "layer_id")

        requested_columns = list(columns)
        resolved_columns = [
            _DATAFRAME_COLUMN_ALIASES.get(column, column)
            for column in requested_columns
        ]

        data = {}
        for requested, resolved in zip(
            requested_columns, resolved_columns, strict=True
        ):
            data[requested] = self._column(resolved, requested, snapshot, names, states)

        dataframe = pandas.DataFrame(data, columns=requested_columns)

        if sort:
            sort_columns = _to_dataframe_sort_columns(sort, dataframe.columns)
            dataframe = dataframe.sort_values(sort_columns).reset_index(drop=True)

        if index is not None and index is not False:
            if index is True:
                raise TypeError(
                    "index=True is not a column. Pass a column name (str), or "
                    "False/None (the default) to keep the RangeIndex."
                )
            dataframe = dataframe.set_index(index)

        return dataframe

    def to_networkx(
        self,
        *,
        module_attribute: str | None = "infomap_module",
        path_attribute: str | None = "infomap_path",
        include_hierarchy: bool = True,
        flow_attribute: str | None = "flow",
    ) -> networkx.Graph:
        """Build a NetworkX graph of the partitioned network.

        Equivalent to :func:`infomap.to_networkx`; see it for the parameters
        and the attribute scheme.

        Returns
        -------
        networkx.Graph or networkx.DiGraph
            ``DiGraph`` when the partitioned network is directed, else
            ``Graph``.
        """
        from .io.export import to_networkx

        return to_networkx(
            self,
            module_attribute=module_attribute,
            path_attribute=path_attribute,
            include_hierarchy=include_hierarchy,
            flow_attribute=flow_attribute,
        )

    def to_igraph(
        self,
        *,
        module_attribute: str | None = "infomap_module",
        path_attribute: str | None = "infomap_path",
        include_hierarchy: bool = True,
        flow_attribute: str | None = "flow",
    ) -> igraph.Graph:
        """Build a python-igraph graph of the partitioned network.

        Equivalent to :func:`infomap.to_igraph`; see it for the parameters
        and the attribute scheme.

        Returns
        -------
        igraph.Graph
            Directed when the partitioned network is directed, else
            undirected.
        """
        from .io.export import to_igraph

        return to_igraph(
            self,
            module_attribute=module_attribute,
            path_attribute=path_attribute,
            include_hierarchy=include_hierarchy,
            flow_attribute=flow_attribute,
        )

    def _column(
        self,
        resolved: str,
        requested: str,
        snapshot: _Snapshot,
        names: dict,
        states: bool,
    ) -> list:
        if resolved == "name":
            return [names.get(nid, nid) for nid in snapshot.node_id]
        if resolved == "label":
            return self._row_labels(snapshot, states)
        if resolved == "state_name":
            state_names = self._state_names
            return [
                state_names.get(sid) or names.get(nid, nid)
                for sid, nid in zip(snapshot.state_id, snapshot.node_id, strict=True)
            ]
        if resolved in _SNAPSHOT_COLUMNS:
            return list(getattr(snapshot, resolved))
        raise _unknown_dataframe_column_error(requested, extra=("label",))
