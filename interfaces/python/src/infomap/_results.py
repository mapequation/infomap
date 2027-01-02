from __future__ import annotations

import functools
import os
import sys
import warnings
from collections.abc import Callable, Sequence
from math import log2
from typing import TYPE_CHECKING, Any, TypeVar

from ._optional import require_pandas
from ._options import LEGACY_SURFACE_WARNING
from .errors import InfomapError, _translate_engine_errors

_Reader = TypeVar("_Reader", bound=Callable[..., Any])

_PACKAGE_PREFIX = os.path.dirname(os.path.abspath(__file__)) + os.sep

# Shared higher-order guard message: asking for physical-node modules on a
# higher-order (multilayer/memory) network without states is ambiguous. Both the
# legacy ``Infomap.get_modules`` path and ``Result.modules()`` raise this exact
# text (and the same ``InfomapError`` type), so migrating between them stays
# byte-identical -- parity is a gate -- while pointing at the ``states=True`` fix.
_HIGHER_ORDER_MODULES_MESSAGE = (
    "Cannot get modules on higher-order network without states. "
    "Call result.modules(states=True) for the state-node partition, "
    "then map state nodes back to physical nodes (and layers) with "
    "result.nodes(states=True)."
)


# The readers of a run that are left on ``Infomap`` through 2.x, and what each is
# on the ``Result``. ``_legacy_reader`` fills it, and ``Result`` looks in it when
# one of these names is typed on a Result.
LEGACY_READERS: dict[str, str] = {}


def _warn_method_deprecated(member: str, advice: str) -> None:
    """Warn that ``Infomap.member`` leaves in 3.0. Call it from the member itself.

    Calls from within the package, such as from the summary card, do not warn.
    """
    # frame 0 is this function, frame 1 the member, and frame 2 what called it. A
    # property has no frame of its own.
    caller = sys._getframe(2)
    if caller.f_code.co_filename.startswith(_PACKAGE_PREFIX):
        return
    warnings.warn(
        f"Infomap.{member} is deprecated and leaves in 3.0; {advice}",
        LEGACY_SURFACE_WARNING,
        stacklevel=3,
    )


def _legacy_reader(replacement: str) -> Callable[[_Reader], _Reader]:
    """Mark a method or the getter of a property as a legacy reader of a run.

    It works as before, and warns that ``replacement`` is what to read instead.
    """

    def mark(func: Any) -> Any:
        member = func.__name__
        LEGACY_READERS[member] = replacement
        advice = f"read {replacement} off the Result returned by im.run() instead."

        @functools.wraps(func)
        def reader(self, *args, **kwargs):
            _warn_method_deprecated(member, advice)
            return func(self, *args, **kwargs)

        return reader

    return mark


if TYPE_CHECKING:
    from ._core import Core


_DEFAULT_DATAFRAME_COLUMNS = ("path", "flow", "name", "node_id")
_DEFAULT_TO_DATAFRAME_COLUMNS = ("node_id", "module_id", "flow", "path", "name")
_DATAFRAME_COLUMN_ALIASES = {"community": "module_id"}


def _unknown_dataframe_column_error(requested, extra=()) -> ValueError:
    # Shared by the legacy accessors and Result._column so both surfaces
    # report the same message and column inventory. ``extra`` names the
    # columns only the caller's surface has: ``Result`` adds ``label``, which
    # the deprecated accessors on the instance never got.
    available = ", ".join(
        sorted(
            {
                *_DEFAULT_TO_DATAFRAME_COLUMNS,
                *extra,
                "child_index",
                "community",
                "depth",
                "layer_id",
                "modular_centrality",
                "state_id",
                "state_name",
            }
        )
    )
    return ValueError(
        f"Unknown DataFrame column {requested!r}. "
        f"Available columns include: {available}."
    )


def plogp(p):
    """Compute ``x * log2(x)`` for each value in ``p``.

    Parameters
    ----------
    p : iterable of float
        Probabilities.

    Returns
    -------
    generator of float
        ``x * log2(x)`` for each ``x`` in ``p``, or ``0`` where ``x <= 0``.
    """
    return (x * log2(x) if x > 0 else 0 for x in p)


def entropy(p):
    """Compute the Shannon entropy of a probability distribution in bits.

    Parameters
    ----------
    p : iterable of float
        Probabilities.

    Returns
    -------
    float
        The entropy ``-sum(x * log2(x) for x in p)``.
    """
    return -sum(plogp(p))


def perplexity(p):
    """Compute the perplexity of a probability distribution.

    The perplexity is ``2 ** entropy(p)``, interpretable as the effective
    number of outcomes in the distribution.

    Parameters
    ----------
    p : iterable of float
        Probabilities.

    Returns
    -------
    float
        The perplexity.
    """
    return 2 ** entropy(p)


def _to_dataframe_sort_columns(sort, dataframe_columns):
    if sort is True:
        sort_columns = [
            column
            for column in ("module_id", "community", "node_id")
            if column in dataframe_columns
        ]
        return sort_columns or list(dataframe_columns)

    if isinstance(sort, str):
        sort_columns = [sort]
    else:
        sort_columns = list(sort)

    missing = [column for column in sort_columns if column not in dataframe_columns]
    if missing:
        available = ", ".join(dataframe_columns)
        raise ValueError(
            f"Cannot sort by unknown DataFrame column {missing[0]!r}. "
            f"Available columns: {available}."
        )

    return sort_columns


class _InfomapResultsMixin:
    # Attributes provided by the composing ``Infomap`` host. Declared under
    # TYPE_CHECKING so pyright resolves these mixin accesses without affecting
    # runtime (annotations only; the host supplies the real values).
    if TYPE_CHECKING:

        @property
        def _core(self) -> Core: ...

        network: Any  # the untyped SWIG network instance

    def _node_table(self, depth_level, states):
        from .result import _Snapshot

        return _Snapshot(self._core.get_node_data(depth_level, states))

    def _node_column(self, nodes, column, depth_level, states):
        """A column of the node table ``nodes``, or another attribute of the
        iterators, which has to be read from one node at a time."""
        if column in nodes.COLUMNS:
            return nodes.pandas_column(column)
        return [getattr(node, column) for node in self.get_nodes(depth_level, states)]

    @_legacy_reader("result.modules()")
    def get_modules(self, depth_level=1, states=False):
        """The module of each node on one level, as ``{node_id: module_id}``.

        ``depth_level`` is ``level`` in :meth:`Result.modules`.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.modules(level, states=states)``.
        """
        # The engine refuses this too, in other words than Result.modules()
        if self._core.haveMemory() and not states:
            raise InfomapError(_HIGHER_ORDER_MODULES_MESSAGE)
        with _translate_engine_errors():
            return self._core.getModules(depth_level, states)

    @_legacy_reader("result.multilevel_modules()")
    def get_multilevel_modules(self, states=False):
        """The module of each node on every level, as ``{node_id: (module_id, ...)}``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.multilevel_modules(states=states)``.
        """
        with _translate_engine_errors():
            return self._core.getMultilevelModules(states)

    @property
    @_legacy_reader("result.modules()")
    def modules(self):
        """The top modules, as pairs of ``(node_id, module_id)``.

        :meth:`Result.modules` returns a dict, so iterate its ``.items()``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.modules()``.
        """
        return self.get_modules().items()

    @property
    @_legacy_reader("result.multilevel_modules()")
    def multilevel_modules(self):
        """The modules on every level, as pairs of ``(node_id, (module_id, ...))``.

        :meth:`Result.multilevel_modules` returns a dict, so iterate its ``.items()``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.multilevel_modules()``.
        """
        return self.get_multilevel_modules().items()

    @_legacy_reader("result.tree()")
    def get_tree(self, depth_level=1, states=False):
        """Iterate the modules and the leaf nodes of the tree, depth first from the root.

        ``depth_level`` is ``level`` in :meth:`Result.tree`.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.tree(level, states=states)``.
        """
        return self._core.iter_tree(depth_level, states)

    @_legacy_reader("result.nodes()")
    def get_nodes(self, depth_level=1, states=False):
        """Iterate the leaf nodes of the tree, depth first from the root.

        ``depth_level`` is ``level`` in :meth:`Result.nodes`.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.nodes(level, states=states)``.
        """
        return self._core.iter_leaf_nodes(depth_level, states)

    @property
    @_legacy_reader("result.tree(states=True)")
    def tree(self):
        """The tree with its state nodes, as from ``get_tree(states=True)``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.tree(states=True)``.
        """
        return self.get_tree(states=True)

    @property
    @_legacy_reader("result.tree(states=False)")
    def physical_tree(self):
        """The tree with its physical nodes, as from ``get_tree(states=False)``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.tree(states=False)``.
        """
        return self.get_tree()

    @property
    @_legacy_reader("result.leaf_modules()")
    def leaf_modules(self):
        """Iterate the modules that contain leaf nodes, depth first from the root.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.leaf_modules()``.
        """
        return self._core.iter_leaf_modules()

    @property
    @_legacy_reader("result.nodes(states=True)")
    def nodes(self):
        """The state nodes, as from ``get_nodes(states=True)``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.nodes(states=True)``.
        """
        return self.get_nodes(states=True)

    @property
    @_legacy_reader("result.nodes(states=False)")
    def physical_nodes(self):
        """The physical nodes, as from ``get_nodes(states=False)``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.nodes(states=False)``.
        """
        return self.get_nodes()

    @_legacy_reader("result.to_dataframe()")
    def get_dataframe(
        self,
        columns: Sequence[str] | None = None,
        *,
        states: bool = True,
        depth_level: int = 1,
    ) -> Any:
        """A pandas DataFrame with one row per leaf node.

        ``columns`` are ``["path", "flow", "name", "node_id"]`` by default, and the rows
        are state nodes unless ``states=False``. Both differ from
        :meth:`Result.to_dataframe`.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.to_dataframe(columns, states=True)``.
        """

        pandas = require_pandas("the DataFrame accessors")

        if columns is None:
            columns = _DEFAULT_DATAFRAME_COLUMNS

        nodes = self._node_table(depth_level, states)
        names = self._core.getNames() if "name" in columns else {}
        data = [
            [names.get(node_id) or node_id for node_id in nodes.node_id]
            if column == "name"
            else self._node_column(nodes, column, depth_level, states)
            for column in columns
        ]
        # Numbered while the frame is built, since a column can be asked for twice
        dataframe = pandas.DataFrame(dict(enumerate(data)), index=range(len(nodes)))
        dataframe.columns = columns
        return dataframe

    @_legacy_reader("result.to_dataframe()")
    def to_dataframe(
        self,
        columns: Sequence[str] | None = None,
        *,
        states: bool = False,
        level: int = 1,
        index: str | bool | None = None,
        sort: bool | str | Sequence[str] = False,
        depth_level: int | None = None,
    ) -> Any:
        """A pandas DataFrame with one row per leaf node.

        Takes the arguments of :meth:`Result.to_dataframe`. It has no ``"label"`` column,
        and the same default columns for every network.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.to_dataframe(...)``.
        """

        pandas = require_pandas("the DataFrame accessors")

        if depth_level is not None:
            level = depth_level
        if columns is None:
            columns = _DEFAULT_TO_DATAFRAME_COLUMNS

        requested_columns = list(columns)
        resolved_columns = [
            _DATAFRAME_COLUMN_ALIASES.get(column, column)
            for column in requested_columns
        ]
        # "state_name" falls back to the physical name, so it needs both maps.
        need_names = bool({"name", "state_name"} & set(resolved_columns))
        names = self._core.getNames() if need_names else {}
        state_names = (
            self._core.getStateNames() if "state_name" in resolved_columns else {}
        )
        nodes = self._node_table(level, states)

        def read(requested, resolved):
            if resolved == "name":
                return [names.get(node_id, node_id) for node_id in nodes.node_id]
            if resolved == "state_name":
                return [
                    state_names.get(state_id) or names.get(node_id, node_id)
                    for state_id, node_id in zip(
                        nodes.state_id, nodes.node_id, strict=True
                    )
                ]
            try:
                return self._node_column(nodes, resolved, level, states)
            except AttributeError as exc:
                raise _unknown_dataframe_column_error(requested) from exc

        data = {
            requested: read(requested, resolved)
            for requested, resolved in zip(
                requested_columns, resolved_columns, strict=True
            )
        }
        dataframe = pandas.DataFrame(data, columns=requested_columns)

        if sort:
            sort_columns = _to_dataframe_sort_columns(sort, dataframe.columns)
            dataframe = dataframe.sort_values(sort_columns).reset_index(drop=True)

        if index not in (None, False):
            dataframe = dataframe.set_index(index)

        return dataframe

    @_legacy_reader("result.names[node_id]")
    def get_name(self, node_id, default=None):
        """The name of a node, or ``default`` if it has none.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.names.get(node_id, default)``.
        """
        name = self._core.getName(node_id)
        return default if name == "" else name

    @_legacy_reader("result.names")
    def get_names(self):
        """The names of the nodes, as ``{node_id: name}``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.names``.
        """
        return self._core.getNames()

    @property
    @_legacy_reader("result.names")
    def names(self):
        """The names of the nodes, as ``{node_id: name}``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.names``.
        """
        return self._core.getNames()

    @_legacy_reader("result.state_names")
    def get_state_names(self):
        """The names of the state nodes, as ``{state_id: name}``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.state_names``.
        """
        return self._core.getStateNames()

    @property
    @_legacy_reader("result.state_names")
    def state_names(self):
        """The names of the state nodes, as ``{state_id: name}``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.state_names``.
        """
        return self._core.getStateNames()

    @_legacy_reader("result.links()")
    def get_links(self, data="weight"):
        """Iterate ``(source, target, weight)``, or the flow with ``data="flow"``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.links(data=data)``.
        """
        if data not in ("weight", "flow"):
            raise ValueError('data must be one of "weight" or "flow"')
        return zip(*self._core.get_link_columns(data != "weight"), strict=True)

    @property
    @_legacy_reader("result.links()")
    def links(self):
        """Iterate ``(source, target, weight)``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.links()``.
        """
        return self.get_links()

    @property
    @_legacy_reader('result.links(data="flow")')
    def flow_links(self):
        """Iterate ``(source, target, flow)``.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.links(data="flow")``.
        """
        return self.get_links(data="flow")

    @property
    def num_nodes(self):
        """The number of state nodes, which in a first-order network are the nodes."""
        return self.network.numNodes()

    @property
    def num_links(self):
        """The number of links."""
        return self.network.numLinks()

    @property
    def num_physical_nodes(self):
        """The number of physical nodes."""
        return self.network.numPhysicalNodes()

    @property
    @_legacy_reader("result.num_top_modules")
    def num_top_modules(self):
        """The number of top modules.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.num_top_modules``.
        """
        return self._core.numTopModules()

    @property
    @_legacy_reader("result.num_non_trivial_top_modules")
    def num_non_trivial_top_modules(self):
        """The number of top modules with more than one node but not all.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.num_non_trivial_top_modules``.
        """
        return self._core.numNonTrivialTopModules()

    @property
    @_legacy_reader("result.num_leaf_modules")
    def num_leaf_modules(self):
        """The number of modules that contain leaf nodes.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.num_leaf_modules``.
        """
        return sum(1 for _ in self._core.iter_leaf_modules())

    @_legacy_reader("result.effective_num_modules()")
    def get_effective_num_modules(self, depth_level=1):
        """The effective number of modules on a level.

        ``depth_level`` is ``level`` in :meth:`Result.effective_num_modules`.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.effective_num_modules(level)``.
        """
        return self._core.getEffectiveNumModules(depth_level)

    @property
    @_legacy_reader("result.effective_num_top_modules")
    def effective_num_top_modules(self):
        """The effective number of top modules.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.effective_num_top_modules``.
        """
        return self.get_effective_num_modules()

    @property
    @_legacy_reader("result.effective_num_leaf_modules")
    def effective_num_leaf_modules(self):
        """The effective number of leaf modules.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.effective_num_leaf_modules``.
        """
        return self.get_effective_num_modules(depth_level=-1)

    @property
    @_legacy_reader("result.num_levels")
    def max_depth(self):
        """The number of levels in the tree.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.num_levels``.
        """
        return self._core.maxTreeDepth()

    @property
    @_legacy_reader("result.num_levels")
    def num_levels(self):
        """The number of levels in the tree.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.num_levels``.
        """
        return self._core.maxTreeDepth()

    @property
    @_legacy_reader("result.have_memory")
    def have_memory(self):
        """True for multilayer and memory networks.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.have_memory``.
        """
        return self._core.haveMemory()

    @property
    @_legacy_reader("result.index_codelength")
    def index_codelength(self):
        """The codelength of the index, between the top modules.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.index_codelength``.
        """
        return self._core.getIndexCodelength()

    @property
    @_legacy_reader("result.module_codelength")
    def module_codelength(self):
        """The codelength within the top modules.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.module_codelength``.
        """
        return self._core.getModuleCodelength()

    @property
    @_legacy_reader("result.one_level_codelength")
    def one_level_codelength(self):
        """The codelength with all nodes in one module.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.one_level_codelength``.
        """
        return self._core.getOneLevelCodelength()

    @property
    @_legacy_reader("result.relative_codelength_savings")
    def relative_codelength_savings(self):
        """The codelength saved, relative to one module.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.relative_codelength_savings``.
        """
        return self._core.getRelativeCodelengthSavings()

    @property
    @_legacy_reader("result.entropy_rate")
    def entropy_rate(self):
        """The entropy rate of the network.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.entropy_rate``.
        """
        return self._core.getEntropyRate()

    @property
    @_legacy_reader("result.meta_codelength")
    def meta_codelength(self):
        """The codelength of the metadata.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.meta_codelength``.
        """
        return self._core.getMetaCodelength()

    @property
    @_legacy_reader("result.meta_entropy")
    def meta_entropy(self):
        """The entropy of the metadata.

        .. deprecated:: 2.15
            Use ``result = im.run(); result.meta_entropy``.
        """
        return self._core.getMetaCodelength(True)
