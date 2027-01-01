from __future__ import annotations

import os
import warnings
from collections.abc import Callable, Iterable, Iterator, Mapping
from typing import TYPE_CHECKING, Any

from .._optional import require_igraph, require_networkx
from .._options import LEGACY_SURFACE_WARNING, _external_stacklevel
from ._arrays import require_modules as _require_modules

if TYPE_CHECKING:
    import igraph  # pyright: ignore[reportMissingImports]  # optional dep, no stubs
    import networkx

    from .._facade import Infomap
    from ..result import Result


__all__ = [
    "annotate_igraph",
    "annotate_igraph_graph",
    "annotate_networkx",
    "annotate_networkx_graph",
    "to_igraph",
    "to_networkx",
    "write_gexf",
    "write_graphml",
]

_DEFAULT_MODULE_ATTRIBUTE = "infomap_module"
_DEFAULT_PATH_ATTRIBUTE = "infomap_path"


def _import_networkx() -> Any:
    # Thin delegate; the shared guard lives in infomap._optional.
    return require_networkx("NetworkX export support")


def _import_igraph() -> Any:
    # Thin delegate; the shared guard lives in infomap._optional.
    return require_igraph("igraph export support")


def _node_attribute_reader(
    *,
    module_attribute: str | None,
    path_attribute: str | None,
    include_hierarchy: bool,
    flow_attribute: str | None,
    stringify: bool = False,
) -> Callable[[tuple[int, ...], Any], dict[str, Any]]:
    """A function from the path and the flow of a node to its attributes."""
    # The annotate family stringifies every value (its documented contract);
    # the to_* builders keep native ints and floats. The path is a string
    # either way.
    level_attributes: list[str] = []

    def read(path: tuple[int, ...], flow: Any) -> dict[str, Any]:
        names = [*map(str, path)]
        values = names if stringify else path
        attributes: dict[str, Any] = {}
        if module_attribute is not None:
            attributes[module_attribute] = values[0]
        if include_hierarchy:
            if path_attribute is not None:
                attributes[path_attribute] = ":".join(names)
            while len(level_attributes) < len(path):
                level_attributes.append(f"infomap_level_{len(level_attributes) + 1}")
            attributes.update(zip(level_attributes, values, strict=False))
        if flow_attribute is not None and flow is not None:
            attributes[flow_attribute] = str(flow) if stringify else flow
        return attributes

    return read


def _attribute_columns(
    rows: Iterable[tuple[int, dict[str, Any]]], num_rows: int
) -> dict[str, list[Any]]:
    """The attributes of ``(row index, attributes)`` pairs, a column for each.

    A row without an attribute has ``None`` there: a path can be shorter than
    the deepest one.
    """
    columns: dict[str, list[Any]] = {}
    for index, attributes in rows:
        for attribute, value in attributes.items():
            column = columns.get(attribute)
            if column is None:
                column = columns[attribute] = [None] * num_rows
            column[index] = value
    return columns


def _flow_by_state_id(infomap: Any) -> dict[int, float]:
    # Read through the engine core, not the deprecated Infomap.nodes property.
    node_data = infomap._core.get_node_data(1, True)
    return dict(zip(node_data.state_id, node_data.flow, strict=True))


def _mapped_assignments(
    infomap: Any,
    node_mapping: Mapping[Any, Any] | None,
) -> dict[Any, tuple[int, ...]]:
    assignments = infomap._core.getMultilevelModules(True)
    if node_mapping is None:
        return assignments
    return {
        node_mapping[internal_id]: path
        for internal_id, path in assignments.items()
        if internal_id in node_mapping
    }


def _mapped_flows(
    infomap: Any,
    node_mapping: Mapping[Any, Any] | None,
) -> dict[Any, float]:
    flows = _flow_by_state_id(infomap)
    if node_mapping is None:
        return flows
    return {
        node_mapping[internal_id]: flow
        for internal_id, flow in flows.items()
        if internal_id in node_mapping
    }


def _validate_node_sets(
    graph_nodes: set[Any],
    assignment_nodes: set[Any],
    *,
    strict: bool,
) -> set[Any]:
    missing_assignments = graph_nodes - assignment_nodes
    extra_assignments = assignment_nodes - graph_nodes
    if strict and missing_assignments:
        raise ValueError(
            "The graph contains nodes without Infomap assignments: "
            f"{sorted(missing_assignments, key=repr)!r}."
        )
    if strict and extra_assignments:
        raise ValueError(
            "Infomap assignments contain nodes not present in the graph: "
            f"{sorted(extra_assignments, key=repr)!r}."
        )
    if missing_assignments or extra_assignments:
        warnings.warn(
            "Infomap export annotated only matching graph nodes; "
            f"{len(missing_assignments)} graph nodes had no assignment and "
            f"{len(extra_assignments)} assignments had no graph node.",
            UserWarning,
            stacklevel=_external_stacklevel(),
        )
    return graph_nodes & assignment_nodes


def _is_igraph_graph(graph: Any) -> bool:
    try:
        ig = _import_igraph()
    except ImportError:
        return False
    return isinstance(graph, ig.Graph)


def _resolve_run_source(im_or_result: Any) -> Any:
    """Return an engine-bearing object for the annotate/write helpers.

    Accepts a run :class:`~infomap.Infomap` / :class:`~infomap.Network`
    (returned unchanged) or the :class:`~infomap.Result` it produced, which
    is generation-checked and unwrapped to its engine — so the annotate/write
    helpers share the ``to_networkx``/``to_igraph`` input contract.
    """
    if hasattr(im_or_result, "_check_generation"):  # Result
        im_or_result._check_generation()
        return im_or_result._engine
    return im_or_result


def _annotate_networkx(
    graph: Any,
    im: Any,
    *,
    node_mapping: Mapping[Any, Any] | None = None,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = None,
    copy: bool = True,
    strict: bool = True,
) -> Any:
    im = _resolve_run_source(im)
    _require_modules(im)

    output_graph = graph.copy() if copy else graph
    assignments = _mapped_assignments(im, node_mapping)
    flows = _mapped_flows(im, node_mapping) if flow_attribute is not None else {}
    graph_nodes = set(output_graph.nodes)
    matching_nodes = _validate_node_sets(
        graph_nodes,
        set(assignments),
        strict=strict,
    )

    read_attributes = _node_attribute_reader(
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
        stringify=True,
    )
    node_data = output_graph.nodes
    for node in matching_nodes:
        node_data[node].update(read_attributes(assignments[node], flows.get(node)))

    return output_graph


def annotate_networkx(
    graph: networkx.Graph,
    im: Infomap | Result,
    *,
    node_mapping: Mapping[Any, Any] | None = None,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = None,
    copy: bool = True,
    strict: bool = True,
) -> networkx.Graph:
    """Return a NetworkX graph annotated with Infomap result attributes.

    Writes each node's module assignment (and optionally its tree path,
    per-level module ids, and flow) as string-valued node attributes, suitable
    for GraphML/GEXF export.

    Parameters
    ----------
    graph : networkx.Graph
        The graph to annotate.
    im : Infomap or Result
        A run :class:`~infomap.Infomap` instance, or the
        :class:`~infomap.Result` it returned (the result's engine is used).
        Raises if :meth:`~infomap.Infomap.run` has not been called.
    node_mapping : mapping, optional
        Mapping from internal Infomap (state) ids to graph node labels, as
        returned by the ``add_*_graph`` adapters. If omitted, graph nodes are
        assumed to be the internal ids.
    module_attribute : str or None, optional
        Node attribute for the top-level module id. Default
        ``"infomap_module"``. Use ``None`` to omit.
    path_attribute : str or None, optional
        Node attribute for the colon-joined tree path. Default
        ``"infomap_path"``. Use ``None`` to omit.
    include_hierarchy : bool, optional
        Also write per-level ``infomap_level_{n}`` attributes (and the path
        attribute). Default ``True``.
    flow_attribute : str or None, optional
        Node attribute for the node flow. Default ``None`` (omitted).
    copy : bool, optional
        Annotate a copy of ``graph`` instead of modifying it in place.
        Default ``True``.
    strict : bool, optional
        Raise :class:`ValueError` when the graph nodes and the Infomap
        assignments do not match exactly. If ``False``, only the matching
        nodes are annotated and a warning is emitted. Default ``True``.

    Returns
    -------
    networkx.Graph
        The annotated graph (a copy when ``copy=True``, otherwise ``graph``).
    """
    return _annotate_networkx(
        graph,
        im,
        node_mapping=node_mapping,
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
        copy=copy,
        strict=strict,
    )


def _annotate_igraph(
    graph: Any,
    im: Any,
    *,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = None,
    copy: bool = True,
    strict: bool = True,
) -> Any:
    ig = _import_igraph()
    if not isinstance(graph, ig.Graph):
        raise TypeError("`graph` must be an igraph.Graph.")
    im = _resolve_run_source(im)
    _require_modules(im)

    output_graph = graph.copy() if copy else graph
    n_vertices = output_graph.vcount()
    assignments = im._core.getMultilevelModules(True)
    flows = _flow_by_state_id(im) if flow_attribute is not None else {}
    graph_nodes = set(range(n_vertices))
    matching_nodes = _validate_node_sets(
        graph_nodes,
        set(assignments),
        strict=strict,
    )

    read_attributes = _node_attribute_reader(
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
        stringify=True,
    )
    columns = _attribute_columns(
        (
            (vertex_id, read_attributes(assignments[vertex_id], flows.get(vertex_id)))
            for vertex_id in matching_nodes
        ),
        n_vertices,
    )
    for attribute, values in columns.items():
        output_graph.vs[attribute] = values

    return output_graph


def annotate_igraph(
    graph: igraph.Graph,
    im: Infomap | Result,
    *,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = None,
    copy: bool = True,
    strict: bool = True,
) -> igraph.Graph:
    """Return a python-igraph graph annotated with Infomap result attributes.

    Writes each vertex's module assignment (and optionally its tree path,
    per-level module ids, and flow) as string-valued vertex attributes,
    suitable for GraphML export. Vertices are matched to Infomap state ids by
    igraph vertex index, as assigned by :meth:`infomap.Infomap.add_igraph_graph`.

    Parameters
    ----------
    graph : igraph.Graph
        The graph to annotate.
    im : Infomap or Result
        A run :class:`~infomap.Infomap` instance, or the
        :class:`~infomap.Result` it returned (the result's engine is used).
        Raises if :meth:`~infomap.Infomap.run` has not been called.
    module_attribute : str or None, optional
        Vertex attribute for the top-level module id. Default
        ``"infomap_module"``. Use ``None`` to omit.
    path_attribute : str or None, optional
        Vertex attribute for the colon-joined tree path. Default
        ``"infomap_path"``. Use ``None`` to omit.
    include_hierarchy : bool, optional
        Also write per-level ``infomap_level_{n}`` attributes (and the path
        attribute). Default ``True``.
    flow_attribute : str or None, optional
        Vertex attribute for the node flow. Default ``None`` (omitted).
    copy : bool, optional
        Annotate a copy of ``graph`` instead of modifying it in place.
        Default ``True``.
    strict : bool, optional
        Raise :class:`ValueError` when the graph vertices and the Infomap
        assignments do not match exactly. If ``False``, only the matching
        vertices are annotated and a warning is emitted. Default ``True``.

    Returns
    -------
    igraph.Graph
        The annotated graph (a copy when ``copy=True``, otherwise ``graph``).
    """
    return _annotate_igraph(
        graph,
        im,
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
        copy=copy,
        strict=strict,
    )


def _result_nodes(result: Any) -> Iterator[tuple[int, Any, tuple[int, ...], float]]:
    """Yield ``(state_id, name, path, flow)`` of the leaf state nodes of a
    ``Result`` (generation-guarded), as ``Result.nodes`` has them."""
    nodes = result._snapshot(1, True)
    names = result._names
    return zip(
        nodes.state_id,
        (names.get(node_id, node_id) for node_id in nodes.node_id),
        nodes.path,
        nodes.flow,
        strict=True,
    )


def _result_links(result: Any):
    """Yield ``(source_state_id, target_state_id, weight)`` for a ``Result``.

    Reads through the public, generation-guarded ``Result.links`` accessor.
    """
    return result.links(data="weight")


def to_networkx(
    result: Result,
    *,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = "flow",
) -> networkx.Graph:
    """Build a NetworkX graph from a :class:`~infomap.Result`.

    Nodes are the result's (state) nodes, keyed by ``state_id``, carrying the
    Infomap node ``name`` plus the module/path/flow attributes. Edges come
    from the partitioned network, with their weights as ``weight``. The
    attribute values keep their native types: module ids are :class:`int`,
    flows and weights are :class:`float`, and the tree path is a
    colon-joined :class:`str` such as ``"1:3"``.

    Parameters
    ----------
    result : Result
        A result returned by :func:`infomap.run` or :meth:`Infomap.run`.
    module_attribute : str or None, optional
        Node attribute for the top-level module id. Default
        ``"infomap_module"``. Use ``None`` to omit.
    path_attribute : str or None, optional
        Node attribute for the colon-joined tree path. Default
        ``"infomap_path"``. Use ``None`` to omit.
    include_hierarchy : bool, optional
        Also write per-level ``infomap_level_{n}`` attributes. Default
        ``True``.
    flow_attribute : str or None, optional
        Node attribute for the node flow. Default ``"flow"``. Use ``None`` to
        omit.

    Returns
    -------
    networkx.Graph or networkx.DiGraph
        ``DiGraph`` when the partitioned network is directed, else ``Graph``.

    See Also
    --------
    infomap.Result.to_networkx : The same conversion as a ``Result`` method.
    annotate_networkx : Annotate an existing graph in place instead
        (string-valued attributes).
    """
    nx = _import_networkx()
    result._check_generation()

    directed = result._summary["directed"]
    graph = nx.DiGraph() if directed else nx.Graph()

    read_attributes = _node_attribute_reader(
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
    )
    for state_id, name, path, flow in _result_nodes(result):
        graph.add_node(state_id, **{"name": name, **read_attributes(path, flow)})

    graph.add_weighted_edges_from(_result_links(result))

    return graph


def to_igraph(
    result: Result,
    *,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = "flow",
) -> igraph.Graph:
    """Build a python-igraph graph from a :class:`~infomap.Result`.

    Vertices are the result's (state) nodes in the order the result yields
    them, carrying the Infomap node ``name`` plus the module/path/flow
    attributes. Edges come from the partitioned network, with their weights as
    ``weight``. The attribute values keep their native types, as in
    :func:`to_networkx`.

    Parameters
    ----------
    result : Result
        A result returned by :func:`infomap.run` or :meth:`Infomap.run`.
    module_attribute, path_attribute, include_hierarchy, flow_attribute
        See :func:`to_networkx`.

    Returns
    -------
    igraph.Graph
        Directed when the partitioned network is directed, else undirected.

    See Also
    --------
    infomap.Result.to_igraph : The same conversion as a ``Result`` method.
    annotate_igraph : Annotate an existing graph in place instead
        (string-valued attributes).
    """
    ig = _import_igraph()

    nodes = list(_result_nodes(result))
    # igraph vertices are dense 0..n-1; map state ids onto that range.
    index_by_state_id = {state_id: index for index, (state_id, *_) in enumerate(nodes)}
    n_vertices = len(nodes)

    directed = result._summary["directed"]
    graph = ig.Graph(n=n_vertices, directed=directed)

    read_attributes = _node_attribute_reader(
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
    )
    columns = _attribute_columns(
        (
            (index, {"name": name, **read_attributes(path, flow)})
            for index, (_, name, path, flow) in enumerate(nodes)
        ),
        n_vertices,
    )
    for attribute, values in columns.items():
        graph.vs[attribute] = values

    edges = []
    weights = []
    for source, target, weight in _result_links(result):
        if source in index_by_state_id and target in index_by_state_id:
            edges.append((index_by_state_id[source], index_by_state_id[target]))
            weights.append(weight)
    if edges:
        graph.add_edges(edges)
        graph.es["weight"] = weights

    return graph


def write_graphml(
    graph: networkx.Graph | igraph.Graph,
    im: Infomap | Result,
    path: str | os.PathLike[str],
    **options: Any,
) -> None:
    """Write a GraphML file with Infomap result attributes on nodes.

    Annotates ``graph`` (without modifying it) and writes it as GraphML.
    Accepts both NetworkX and python-igraph graphs; the graph type selects
    the annotate helper and writer.

    Parameters
    ----------
    graph : networkx.Graph or igraph.Graph
        The graph to annotate and write.
    im : Infomap or Result
        A run :class:`~infomap.Infomap` instance, or the
        :class:`~infomap.Result` it returned (the result's engine is used).
    path : str or os.PathLike
        Output file path.
    **options
        Passed through to :func:`annotate_networkx` or
        :func:`annotate_igraph` (e.g. ``module_attribute``,
        ``flow_attribute``, ``strict``). The special key ``writer_options``
        (a dict) is instead passed to the underlying GraphML writer.

    Returns
    -------
    None
    """
    path = os.fsdecode(path)
    if _is_igraph_graph(graph):
        writer_options = dict(options.pop("writer_options", {}))
        annotated_graph = _annotate_igraph(
            graph,
            im,
            **options,
        )
        annotated_graph.write_graphml(path, **writer_options)
        return

    nx = _import_networkx()
    writer_options = dict(options.pop("writer_options", {}))
    annotated_graph = _annotate_networkx(
        graph,
        im,
        **options,
    )
    nx.write_graphml(annotated_graph, path, **writer_options)


def write_gexf(
    graph: networkx.Graph,
    im: Infomap | Result,
    path: str | os.PathLike[str],
    **options: Any,
) -> None:
    """Write a GEXF file with Infomap result attributes on NetworkX nodes.

    Annotates ``graph`` (without modifying it) and writes it as GEXF via
    NetworkX.

    Parameters
    ----------
    graph : networkx.Graph
        The graph to annotate and write.
    im : Infomap or Result
        A run :class:`~infomap.Infomap` instance, or the
        :class:`~infomap.Result` it returned (the result's engine is used).
    path : str or os.PathLike
        Output file path.
    **options
        Passed through to :func:`annotate_networkx` (e.g.
        ``module_attribute``, ``flow_attribute``, ``strict``). The special
        key ``writer_options`` (a dict) is instead passed to
        ``networkx.write_gexf``.

    Returns
    -------
    None

    Raises
    ------
    NotImplementedError
        If ``graph`` is a python-igraph graph: python-igraph has no native
        GEXF writer. Use :func:`write_graphml` or pass a NetworkX graph.
    """
    if _is_igraph_graph(graph):
        raise NotImplementedError(
            "GEXF export for igraph graphs is not supported because "
            "python-igraph does not provide a native GEXF writer. Use "
            "`write_graphml()` for igraph graphs or pass a NetworkX graph."
        )

    path = os.fsdecode(path)
    nx = _import_networkx()
    writer_options = dict(options.pop("writer_options", {}))
    annotated_graph = _annotate_networkx(
        graph,
        im,
        **options,
    )
    nx.write_gexf(annotated_graph, path, **writer_options)


# The pre-2.16 spellings. ``to_networkx`` / ``from_networkx`` never carried a
# ``_graph`` suffix, so these two were the odd ones out (#791); they keep
# working through 2.x and leave in 3.0.


def annotate_networkx_graph(
    graph: networkx.Graph,
    im: Infomap | Result,
    *,
    node_mapping: Mapping[Any, Any] | None = None,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = None,
    copy: bool = True,
    strict: bool = True,
) -> networkx.Graph:
    """Deprecated spelling of :func:`annotate_networkx`.

    Same parameters, spelled out so introspection, completion and type
    checking see them.

    .. deprecated:: 2.16
        Use :func:`annotate_networkx`; this name leaves in 3.0.
    """
    warnings.warn(
        "annotate_networkx_graph is deprecated and leaves in 3.0; call "
        "annotate_networkx with the same arguments.",
        LEGACY_SURFACE_WARNING,
        stacklevel=_external_stacklevel(),
    )
    return annotate_networkx(
        graph,
        im,
        node_mapping=node_mapping,
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
        copy=copy,
        strict=strict,
    )


def annotate_igraph_graph(
    graph: igraph.Graph,
    im: Infomap | Result,
    *,
    module_attribute: str | None = _DEFAULT_MODULE_ATTRIBUTE,
    path_attribute: str | None = _DEFAULT_PATH_ATTRIBUTE,
    include_hierarchy: bool = True,
    flow_attribute: str | None = None,
    copy: bool = True,
    strict: bool = True,
) -> igraph.Graph:
    """Deprecated spelling of :func:`annotate_igraph`.

    Same parameters, spelled out so introspection, completion and type
    checking see them.

    .. deprecated:: 2.16
        Use :func:`annotate_igraph`; this name leaves in 3.0.
    """
    warnings.warn(
        "annotate_igraph_graph is deprecated and leaves in 3.0; call "
        "annotate_igraph with the same arguments.",
        LEGACY_SURFACE_WARNING,
        stacklevel=_external_stacklevel(),
    )
    return annotate_igraph(
        graph,
        im,
        module_attribute=module_attribute,
        path_attribute=path_attribute,
        include_hierarchy=include_hierarchy,
        flow_attribute=flow_attribute,
        copy=copy,
        strict=strict,
    )
