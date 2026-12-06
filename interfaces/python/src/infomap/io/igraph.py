from __future__ import annotations

import math
import warnings
from collections.abc import Iterable, Mapping
from numbers import Integral, Real
from typing import TYPE_CHECKING, Any

from .._optional import require_igraph
from .._options import _UNSET, _external_stacklevel
from ..errors import InfomapError
from ._arrays import apply_node_meta_data, community_node_data

if TYPE_CHECKING:
    import igraph  # pyright: ignore[reportMissingImports]  # optional dep, no stubs

    from .._options import Options

# The only user-facing name here; the adapter (add_igraph_graph) and helpers are
# reached through Network.from_igraph / infomap.run(). Curated so the submodule
# stops surfacing its plumbing (require_igraph, community_node_data, ...).
__all__ = ["find_igraph_communities"]


def _import_igraph() -> Any:
    # Thin delegate kept for backwards compatibility (tests import it); the
    # shared guard lives in infomap._optional.
    return require_igraph("igraph graph support")


def _validate_igraph_graph(g: Any) -> Any:
    ig = _import_igraph()
    if not isinstance(g, ig.Graph):
        raise TypeError("`g` must be an igraph.Graph.")
    return ig


def _is_missing(value: Any) -> bool:
    return value is None or (isinstance(value, Real) and math.isnan(value))


def _validate_weight_values(values: Iterable[Any], *, name: str) -> list[float]:
    weights = list(values)
    for value in weights:
        if _is_missing(value):
            raise ValueError(f"`{name}` cannot contain missing or NaN values.")
        if not isinstance(value, Real) or isinstance(value, bool):
            raise ValueError(f"`{name}` must contain numeric values.")
    return [float(value) for value in weights]


# How many edges the unread-weight check inspects; a sample is enough to name
# the candidate attributes.
_UNREAD_WEIGHT_SAMPLE = 100


def _warn_unread_edge_weights(g: Any) -> None:
    """Warn that numeric edge attributes were not read as link weights.

    With ``edge_weights=None`` the adapter reads a ``"weight"`` edge attribute
    and otherwise gives every edge weight 1. A graph whose weights live under
    another name, such as ``g.es["strength"]``, therefore ran unweighted with
    no sign that its numbers were ignored.
    """
    candidates = []
    for edge in g.es[:_UNREAD_WEIGHT_SAMPLE]:
        for key, value in edge.attributes().items():
            if (
                isinstance(value, Real)
                and not isinstance(value, bool)
                and not math.isnan(value)
                and key not in candidates
            ):
                candidates.append(key)
    if not candidates:
        return
    names = ", ".join(repr(key) for key in candidates)
    warnings.warn(
        "the graph has no 'weight' edge attribute, so every link got weight 1, "
        f"but its edges carry other numeric attributes: {names}. To use one as "
        f"the link weight, name it: infomap.Network.from_igraph(g, "
        f"edge_weights={candidates[0]!r}) or infomap.find_igraph_communities(g, "
        f"edge_weights={candidates[0]!r}).",
        UserWarning,
        stacklevel=_external_stacklevel(),
    )


def _edge_weights(g: Any, edge_weights: str | Iterable[Any] | None) -> list[float]:
    if edge_weights is None:
        # Mirror the networkx adapter's ``weight="weight"`` default: read a
        # "weight" edge attribute when the graph carries one, otherwise treat
        # every edge as weight 1. Previously this always returned unit weights,
        # silently partitioning a weighted igraph graph as if it were unweighted
        # (a wrong result with no warning, unlike networkx which reads weights).
        if "weight" in g.es.attributes():
            return _validate_weight_values(g.es["weight"], name="weight")
        _warn_unread_edge_weights(g)
        return [1.0] * g.ecount()

    if isinstance(edge_weights, str):
        if edge_weights not in g.es.attributes():
            raise ValueError(
                f"`edge_weights` edge attribute {edge_weights!r} does not exist."
            )
        return _validate_weight_values(g.es[edge_weights], name="edge_weights")

    try:
        weights = list(edge_weights)
    except TypeError as exc:
        raise ValueError(
            "`edge_weights` must be None, an igraph edge attribute name, "
            "or a sequence with one value per edge."
        ) from exc

    if len(weights) != g.ecount():
        raise ValueError("`edge_weights` must contain one value per edge.")
    return _validate_weight_values(weights, name="edge_weights")


def _vertex_attribute(g, attribute):
    if attribute not in g.vs.attributes():
        return None
    values = list(g.vs[attribute])
    if any(_is_missing(value) for value in values):
        raise ValueError(
            f"`{attribute}` vertex attribute cannot contain missing or NaN values."
        )
    return values


def _integer_like(value, *, name):
    if isinstance(value, bool):
        raise ValueError(f"`{name}` values must be integer-like or non-missing labels.")
    if isinstance(value, Integral):
        return int(value)
    # Non-Integral Real (e.g. a float): convert through float, which is what a
    # finite integer-valued Real already is here. ``Real`` is an ABC pyright
    # cannot convert directly, but ``float(value)`` is sound and equivalent.
    if isinstance(value, Real) and math.isfinite(value) and int(float(value)) == value:
        return int(float(value))
    raise ValueError(f"`{name}` values must be integer-like.")


def _node_ids(values, *, name: str = "node_id"):
    # ``name`` is the vertex attribute the values were read from, as the caller
    # spelled it, so an error names the attribute -- not a keyword the caller
    # may never have typed (node_id_attribute vs the deprecated node_id).
    if all(isinstance(value, Real) and not isinstance(value, bool) for value in values):
        ids = [_integer_like(value, name=name) for value in values]
        # Coercing integer-valued floats to ints can make two textually distinct
        # labels (e.g. 1 and 1.0, or 2 and 2.0) collapse onto the same physical
        # id. Detect that here and name the colliding labels instead of silently
        # merging two vertices into one physical node.
        labels_by_id: dict[int, Any] = {}
        for label, _node_id in zip(values, ids, strict=True):
            seen = labels_by_id.setdefault(_node_id, label)
            if repr(seen) != repr(label):
                raise ValueError(
                    f"`{name}` labels {seen!r} and {label!r} both map to physical "
                    f"id {_node_id}. Use distinct integer-valued node ids."
                )
        return ids, {_node_id: str(_node_id) for _node_id in dict.fromkeys(ids)}

    # Non-numeric (or mixed) labels: key by identity-as-written. Dict equality
    # would otherwise merge textually distinct but ``==``-equal keys (e.g. 1 and
    # 1.0, or 1 and True) into one physical node. Apply the same guard as the
    # all-integer branch above: collapse genuine duplicates, but reject a
    # repr-distinct collision instead of silently merging two vertices.
    label_to_id: dict[Any, int] = {}
    canonical: dict[Any, Any] = {}
    ids = []
    for label in values:
        if label in label_to_id:
            seen = canonical[label]
            if repr(seen) != repr(label):
                raise ValueError(
                    f"`{name}` labels {seen!r} and {label!r} are distinct but "
                    f"collide as the same key. Use distinct node ids."
                )
        else:
            label_to_id[label] = len(label_to_id)
            canonical[label] = label
        ids.append(label_to_id[label])
    names = {_node_id: str(label) for label, _node_id in label_to_id.items()}
    return ids, names


def _layer_ids(values, *, name: str = "layer_id"):
    return [_integer_like(value, name=name) for value in values]


def _vertex_names(g):
    if "name" not in g.vs.attributes():
        return None
    return [None if name is None else str(name) for name in g.vs["name"]]


def add_igraph_graph(
    infomap: Any,
    g: Any,
    *,
    edge_weights: str | Iterable[Any] | None = None,
    vertex_weights: Any = None,
    node_id: str = "node_id",
    layer_id: str = "layer_id",
    multilayer_inter_intra_format: bool = True,
    meta_attribute: str | None = None,
) -> dict[int, Any]:
    """Add a python-igraph graph to an Infomap instance.

    Directedness
    ------------
    Auto-detected from the graph: when ``g.is_directed()`` is true and no flow
    model has been set on the instance, the ``directed`` flag is enabled. (The
    graph-library adapters diverge here: networkx and igraph auto-detect via
    ``is_directed()``; ``add_scipy_sparse_matrix`` defaults ``directed=False``;
    ``add_edge_index`` defaults ``directed=True``.)

    Weight parameter
    ----------------
    This adapter names its edge-weight parameter ``edge_weights`` (an edge
    attribute name, an explicit per-edge sequence, or ``None`` for unit
    weights). The other adapters use different names: networkx ``weight``, scipy
    ``weighted`` (a bool), edge_index ``edge_weight``.
    """
    _validate_igraph_graph(g)
    if vertex_weights is not None:
        raise ValueError(
            "`vertex_weights` is not supported by infomap's igraph adapter yet."
        )

    if g.is_directed():
        infomap._core.note_inferred_flow_model("directed")

    names = _vertex_names(g)
    weights = _edge_weights(g, edge_weights)
    vertices = list(range(g.vcount()))
    phys_values = _vertex_attribute(g, node_id)
    layer_values = _vertex_attribute(g, layer_id)
    is_state_network = phys_values is not None
    is_multilayer_network = phys_values is not None and layer_values is not None

    phys_names = {}
    if is_state_network:
        phys, phys_names = _node_ids(phys_values, name=node_id)
    else:
        phys = vertices
    layers = _layer_ids(layer_values, name=layer_id) if is_multilayer_network else None

    for _node_id, name in phys_names.items():
        infomap.set_name(_node_id, name)

    if is_multilayer_network:
        assert layers is not None  # implied by is_multilayer_network (see above)
        for vertex_id in vertices:
            # The vertex name travels with the state node, as on the
            # state-network branch below (#798).
            name = names[vertex_id] if names is not None else None
            infomap.network.add_multilayer_node(
                vertex_id,
                layers[vertex_id],
                phys[vertex_id],
                1.0,
                name=name,
            )
    elif is_state_network:
        for vertex_id in vertices:
            name = names[vertex_id] if names is not None else None
            infomap.add_state_node(vertex_id, phys[vertex_id], name=name)
    else:
        for vertex_id in vertices:
            name = names[vertex_id] if names is not None else None
            infomap.add_node(vertex_id, name=name)

    edges = g.get_edgelist()
    if is_multilayer_network:
        assert layers is not None  # implied by is_multilayer_network (see above)
        for edge_index, (source, target) in enumerate(edges):
            source_layer_id = layers[source]
            target_layer_id = layers[target]
            source_node_id = phys[source]
            target_node_id = phys[target]
            weight = weights[edge_index]

            if multilayer_inter_intra_format:
                if source_layer_id == target_layer_id:
                    infomap.add_multilayer_intra_link(
                        source_layer_id,
                        source_node_id,
                        target_node_id,
                        weight,
                    )
                else:
                    if source_node_id != target_node_id:
                        raise ValueError(
                            "Multilayer intra/inter format does not support 'diagonal' links. "
                            "Use `multilayer_inter_intra_format=False`"
                        )
                    infomap.add_multilayer_inter_link(
                        source_layer_id,
                        source_node_id,
                        target_layer_id,
                        weight,
                    )
            else:
                infomap.network.add_multilayer_state_link(
                    source,
                    source_layer_id,
                    source_node_id,
                    target,
                    target_layer_id,
                    target_node_id,
                    weight,
                )
    else:
        for edge_index, (source, target) in enumerate(edges):
            infomap.add_link(source, target, weights[edge_index])

    if meta_attribute is not None:
        meta_values = _vertex_attribute(g, meta_attribute)
        if meta_values is None:
            raise ValueError(
                f"`meta_attribute` vertex attribute {meta_attribute!r} does not exist."
            )
        # add_igraph_graph registers one node per vertex using the vertex index
        # as the (state) id, so meta is keyed by vertex index.
        apply_node_meta_data(infomap, zip(vertices, meta_values, strict=True))

    if names is None:
        return {vertex_id: vertex_id for vertex_id in vertices}
    return {vertex_id: names[vertex_id] for vertex_id in vertices}


def _membership_and_flows(infomap, g, node_mapping):
    # Map results back through the ``node_mapping`` the adapter built rather than
    # assuming the engine hands back exactly the dense ``state_id`` range
    # ``[0, g.vcount())``. ``add_igraph_graph`` registers one state node per
    # igraph vertex, using the vertex index as the state id, so the mapping's
    # keys are precisely the state ids that correspond to a real vertex.
    #
    # Multilayer runs can mint *additional* leaf state nodes (inter-layer
    # relaxation, matchable ids) whose state ids fall outside that range. The old
    # path skipped them with a numeric ``state_id >= vcount`` bounds check and
    # then raised "Could not align ..." if that left any real vertex unset.
    # Selecting the registered vertices via ``node_mapping`` membership is robust
    # to those extra ids and mirrors how the networkx helper maps results back.
    membership = [None] * g.vcount()
    flows = [None] * g.vcount()
    module_ids = {}

    for node in community_node_data(infomap):
        if node.state_id not in node_mapping:
            continue
        vertex_id = node.state_id
        if node.module_id not in module_ids:
            module_ids[node.module_id] = len(module_ids)
        membership[vertex_id] = module_ids[node.module_id]
        flows[vertex_id] = node.flow

    if any(value is None for value in membership):
        raise InfomapError("Could not align Infomap membership with igraph vertices.")

    return membership, flows


def find_igraph_communities(
    g: igraph.Graph,
    *,
    edge_weights: str | Iterable[Any] | None = None,
    vertex_weights: Any = None,
    options: Options | Mapping[str, Any] | None = None,
    trials: int | None = None,
    node_id_attribute: str = "node_id",
    layer_id_attribute: str = "layer_id",
    multilayer_inter_intra_format: bool = True,
    module_attribute: str | None = None,
    flow_attribute: str | None = None,
    meta_attribute: str | None = None,
    node_id: str | None = _UNSET,
    layer_id: str | None = _UNSET,
    **infomap_options: Any,
) -> igraph.VertexClustering:
    """Find communities in a python-igraph graph.

    This helper builds an :class:`~infomap.Infomap` instance from ``g`` (via
    :meth:`Infomap.add_igraph_graph`), runs Infomap, and returns the top-level
    partition as an igraph clustering.

    Parameters
    ----------
    g : igraph.Graph
        A python-igraph graph.
    edge_weights : str, sequence, or None, optional
        Edge weight attribute name or an explicit sequence with one value per
        edge. Default ``None`` auto-detects a ``"weight"`` edge attribute
        (mirroring the networkx adapter) and uses it when present, treating the
        graph as unweighted otherwise. The ``edge_weights`` / ``vertex_weights``
        names match python-igraph's own ``community_infomap`` signature; the
        networkx counterpart :func:`~infomap.find_communities` uses ``weight``.
    vertex_weights : None, optional
        Accepted for igraph API familiarity but not supported yet.
    options : Options, mapping, or None, optional
        Base engine configuration carried the 3.0-safe way -- an
        :class:`~infomap.Options` instance or a mapping. Any bare keyword below
        (and an explicit ``trials`` / ``num_trials``) takes precedence.
    trials : int, optional
        Number of independent trials; the best solution is kept. Convenience
        alias for the ``num_trials`` Infomap option. Pass ``trials`` or
        ``num_trials``, not both; if neither is given the engine default
        ``num_trials=1`` applies -- raise it for research runs.
    node_id_attribute : str, optional
        Vertex attribute for physical node ids, implying a state network.
        Default ``"node_id"``.
    layer_id_attribute : str, optional
        Vertex attribute for layer ids, implying a multilayer network when the
        physical-id attribute is also present. Default ``"layer_id"``.
    multilayer_inter_intra_format : bool, optional
        Use intra/inter format to simulate inter-layer links. Default
        ``True``.
    module_attribute : str, optional
        If set, write each vertex's module id back to this vertex attribute
        on ``g``.
    flow_attribute : str, optional
        If set, write each vertex's flow back to this vertex attribute on
        ``g``.
    meta_attribute : str, optional
        Vertex attribute to read categorical metadata from. Values are
        encoded to integers in first-seen order and set as Infomap
        metadata; vertices with missing values are skipped. Raises
        :class:`ValueError` if the attribute does not exist.
    node_id, layer_id : str, optional
        .. deprecated:: 2.16
            The pre-2.16 spellings of ``node_id_attribute`` and
            ``layer_id_attribute``; they emit a :class:`DeprecationWarning`
            and leave in 3.0.
    **infomap_options
        Engine options passed to :class:`infomap.Infomap`. The engine is quiet
        by default; call ``infomap.enable_log()`` for the log. Prefer carrying
        non-common options via the ``options=`` argument above (the 3.0-safe
        path).

    Returns
    -------
    igraph.VertexClustering
        The top-level partition, with the codelength of the solution attached
        as a ``codelength`` attribute. For an empty graph, an empty
        clustering with ``codelength`` 0.0 is returned without running
        Infomap. This is the same type python-igraph's own community methods
        return (e.g. ``Graph.community_infomap``); the networkx counterpart
        :func:`~infomap.find_communities` instead returns a ``list`` of
        ``set`` -- each finder returns its ecosystem's idiomatic partition
        type, so the shape differs by design.

    Raises
    ------
    ValueError
        If both ``trials`` and ``num_trials`` are passed.
    """
    ig = _validate_igraph_graph(g)
    if trials is not None and "num_trials" in infomap_options:
        raise ValueError("Pass only one of `trials` and `num_trials`.")
    from .._renamed import renamed_keyword

    node_id_attribute = renamed_keyword(
        "find_igraph_communities",
        new_name="node_id_attribute",
        new_value=node_id_attribute,
        old_name="node_id",
        old_value=node_id,
        default="node_id",
    )
    layer_id_attribute = renamed_keyword(
        "find_igraph_communities",
        new_name="layer_id_attribute",
        new_value=layer_id_attribute,
        old_name="layer_id",
        old_value=layer_id,
        default="layer_id",
    )
    if g.vcount() == 0:
        # No engine is built for an empty graph, so the constructor's merge --
        # where a removed field typed here is normally announced -- never
        # runs; announce it before returning (#915).
        from .networkx import _announce_removed_fields

        _announce_removed_fields(options, infomap_options)
        if module_attribute is not None:
            g.vs[module_attribute] = []
        if flow_attribute is not None:
            g.vs[flow_attribute] = []
        clustering = ig.VertexClustering(g, membership=[])
        clustering.codelength = 0.0
        return clustering

    from .._facade import Infomap

    # The options= carrier goes through as the base configuration and the
    # caller's bare keyword arguments override it (Infomap()'s own merge rule),
    # with the `trials` alias applied on top. num_trials is left to the engine
    # default (1), matching infomap.run(). The engine is quiet by default, so
    # silent is not forced (a deprecated bare kwarg leaving in 3.0); no_file_output
    # is not forced either (redundant without an output directory). The carrier
    # is not flattened into keywords: an Options instance announced its removed
    # fields where it was built, and flattened fields would be announced again
    # by the merge as if freshly typed (#915).
    engine_options = dict(infomap_options)
    if trials is not None:
        engine_options["num_trials"] = trials

    infomap = Infomap(options=options, **engine_options)
    node_mapping = add_igraph_graph(
        infomap,
        g,
        edge_weights=edge_weights,
        vertex_weights=vertex_weights,
        node_id=node_id_attribute,
        layer_id=layer_id_attribute,
        multilayer_inter_intra_format=multilayer_inter_intra_format,
        meta_attribute=meta_attribute,
    )
    infomap.run()

    membership, flows = _membership_and_flows(infomap, g, node_mapping)
    if module_attribute is not None:
        g.vs[module_attribute] = membership
    if flow_attribute is not None:
        g.vs[flow_attribute] = flows

    clustering = ig.VertexClustering(g, membership=membership)
    clustering.codelength = infomap.codelength
    return clustering
