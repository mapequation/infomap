from __future__ import annotations

import warnings
from collections.abc import Mapping
from numbers import Integral, Real
from typing import TYPE_CHECKING, Any

from .._network_input import IntraInterLinks, add_link_columns
from .._options import _UNSET, _external_stacklevel
from ._arrays import apply_node_meta_data, community_node_data

if TYPE_CHECKING:
    import networkx

    from .._options import Options

# _run_networkx and add_networkx_graph are internal plumbing shared with the
# facade and the docs notebooks; only find_communities is public API.
__all__ = ["find_communities"]


# The engine's node ids are unsigned 32-bit ints.
_MAX_NODE_ID = 2**32 - 1


def _is_node_id(label):
    # ``Integral`` rather than ``int``: a NumPy integer is not an ``int``, and
    # a graph built from an array carries them as labels. Bools are excluded
    # (``True`` is an ``Integral``; ``numpy.bool_`` is not).
    return (
        isinstance(label, Integral)
        and not isinstance(label, bool)
        and 0 <= int(label) <= _MAX_NODE_ID
    )


def _label_to_internal_id(labels):
    if not labels:
        return {}
    # Identity map only when EVERY label is an integer (bools excluded) that
    # the engine takes as a node id: a mix like [1, "a"] must enumerate, or "a"
    # would map to itself and reach add_node, and so must a negative or too
    # large int, such as networkx's own -1. The id is a plain ``int`` whatever
    # integer type the label is, so the engine and the result keys never see a
    # NumPy scalar.
    if all(_is_node_id(label) for label in labels):
        return {label: int(label) for label in labels}
    return {label: index for index, label in enumerate(labels)}


# How many edges the unread-weight check inspects. It only runs when no edge
# carried the weight key, and a sample is enough to name the candidates.
_UNREAD_WEIGHT_SAMPLE = 100


def _warn_unread_edge_weights(g, weight):
    """Warn that numeric edge data was not read as link weights.

    The adapter reads one edge-data key (``weight="weight"`` by default) and
    falls back to weight 1 where it is missing. A graph built with another key,
    such as ``nx.from_pandas_edgelist(df, edge_attr="passengers")``, therefore
    ran unweighted with no sign that its numbers were ignored. Called only when
    no edge carried ``weight``, so it costs nothing on a graph that has it.
    """
    candidates = []
    for index, (_source, _target, data) in enumerate(g.edges.data()):
        if index >= _UNREAD_WEIGHT_SAMPLE:
            break
        for key, value in data.items():
            if (
                isinstance(value, Real)
                and not isinstance(value, bool)
                and key not in candidates
            ):
                candidates.append(key)
    if not candidates:
        return
    names = ", ".join(repr(key) for key in candidates)
    warnings.warn(
        f"no edge has a {weight!r} attribute, so every link got weight 1, but "
        f"the edges carry other numeric data: {names}. To use one as the link "
        f"weight, name it: infomap.Network.from_networkx(g, "
        f"weight={candidates[0]!r}) or infomap.find_communities(g, "
        f"weight={candidates[0]!r}). Pass weight=None to run unweighted "
        "without this warning.",
        UserWarning,
        stacklevel=_external_stacklevel(),
    )


# Stands for the weight of an edge that has none: None is a value an edge can
# carry, and the engine refuses it.
_NO_WEIGHT = object()


def _weighted_edges(g, weight):
    """Yield ``(source, target, weight)`` per edge, ``_NO_WEIGHT`` where unset.

    The edges of ``g.edges``, in its order. Its views make a tuple and two calls
    per edge, which costs more than the engine needs to store the link, so a
    graph without parallel edges is read from its adjacency.
    """
    if g.is_multigraph():
        yield from g.edges.data(weight, default=_NO_WEIGHT)
        return
    directed = g.is_directed()
    seen = set()
    for source, neighbors in g.adjacency():
        for target, data in neighbors.items():
            if target not in seen:
                yield source, target, data.get(weight, _NO_WEIGHT)
        if not directed:
            seen.add(source)


def _announce_removed_fields(options, infomap_options):
    from .._options import _warn_removed_overrides

    _warn_removed_overrides(infomap_options, "init")
    if isinstance(options, Mapping):
        _warn_removed_overrides(options, "init")


def _state_label_name(label, attribute_name):
    # Decided per node, not from the first label of the graph: a string label
    # is the name, any other label type (an int, a tuple, ...) is not and the
    # "name" attribute stands in. Labels may be mixed -- _label_to_internal_id
    # enumerates [1, "a"] -- and a graph-wide rule read off the first label
    # would hand an int to the std::string name parameter for the rest.
    return label if isinstance(label, str) else attribute_name


def _stable_unique_labels(labels):
    unique = []
    seen = set()
    for label in labels:
        if label in seen:
            continue
        seen.add(label)
        unique.append(label)
    return unique


def _communities_from_infomap(infomap, node_mapping):
    communities = {}

    for node in community_node_data(infomap):
        # Multilayer/relaxation runs can mint extra leaf state nodes whose ids
        # aren't registered vertices; skip them (mirrors the igraph helper).
        if node.state_id not in node_mapping:
            continue
        original_node = node_mapping[node.state_id]
        communities.setdefault(node.module_id, set()).add(original_node)

    return list(communities.values())


def _set_networkx_node_attributes(
    g, infomap, node_mapping, module_attribute, flow_attribute
):
    if module_attribute is None and flow_attribute is None:
        return

    for node in community_node_data(infomap):
        if node.state_id not in node_mapping:
            continue
        original_node = node_mapping[node.state_id]
        if module_attribute is not None:
            g.nodes[original_node][module_attribute] = node.module_id
        if flow_attribute is not None:
            g.nodes[original_node][flow_attribute] = node.flow


def _to_internal_partition(initial_partition, node_mapping):
    if initial_partition is None or not isinstance(initial_partition, Mapping):
        return initial_partition

    internal_by_label = {label: node_id for node_id, label in node_mapping.items()}
    return {
        internal_by_label.get(node_id, node_id): module_id
        for node_id, module_id in initial_partition.items()
    }


def _run_networkx(
    g: Any,
    *,
    weight: str | None = "weight",
    node_id: str = "node_id",
    layer_id: str = "layer_id",
    multilayer_inter_intra_format: bool = True,
    initial_partition: Any = None,
    meta_attribute: str | None = None,
    options: Any = None,
    **infomap_options: Any,
) -> tuple[Any, Any, dict[int, Any]]:
    from .._facade import Infomap

    # The Python API is quiet by default (Infomap defaults silent=True), so the
    # finder does not force silent (a deprecated bare kwarg leaving in 3.0) or
    # no_file_output (redundant: the library surface writes no files without an
    # output directory). Both stay overridable through infomap_options.
    # The options= carrier travels as itself rather than flattened into
    # keywords: an Options instance announced its removed fields where it was
    # built, and flattening it would present every field as a freshly typed
    # keyword to the merge, which announces them again (#915).
    infomap = Infomap(options=options, **infomap_options)
    node_mapping = add_networkx_graph(
        infomap,
        g,
        weight=weight,
        node_id=node_id,
        layer_id=layer_id,
        multilayer_inter_intra_format=multilayer_inter_intra_format,
        meta_attribute=meta_attribute,
    )
    result = infomap.run(
        initial_partition=_to_internal_partition(initial_partition, node_mapping)
    )
    # Return the Result alongside the engine so callers can read off the
    # supported Result surface instead of the deprecated instance mirror.
    return infomap, result, node_mapping


def find_communities(
    g: networkx.Graph,
    *,
    weight: str | None = "weight",
    node_id_attribute: str = "node_id",
    layer_id_attribute: str = "layer_id",
    multilayer_inter_intra_format: bool = True,
    options: Options | Mapping[str, Any] | None = None,
    trials: int | None = None,
    initial_partition: Mapping[Any, Any] | None = None,
    module_attribute: str | None = None,
    flow_attribute: str | None = None,
    meta_attribute: str | None = None,
    node_id: str | None = _UNSET,
    layer_id: str | None = _UNSET,
    **infomap_options: Any,
) -> list[set[Any]]:
    """Find communities in a NetworkX-style graph.

    This is the NetworkX variant; its igraph counterpart is
    :func:`~infomap.find_igraph_communities`. The unqualified name is kept
    for backward compatibility.

    This helper is duck-typed and does not import NetworkX. It accepts the same
    graph objects as :meth:`Infomap.add_networkx_graph`, runs Infomap, and
    returns communities using the original graph node labels.

    Parameters
    ----------
    g : nx.Graph
        A NetworkX-compatible graph.
    weight : str or None, optional
        Key to look up link weight in edge data if present. Default
        ``"weight"``. Use ``None`` to treat every edge as weight 1. The name
        matches networkx; the igraph counterpart
        :func:`~infomap.find_igraph_communities` uses ``edge_weights`` /
        ``vertex_weights`` (python-igraph's own ``community_infomap`` names).
    node_id_attribute : str, optional
        Node attribute for physical node ids, implying a state network.
        Default ``"node_id"``.
    layer_id_attribute : str, optional
        Node attribute for layer ids, implying a multilayer network. Default
        ``"layer_id"``.
    multilayer_inter_intra_format : bool, optional
        Use intra/inter format to simulate inter-layer links. Default
        ``True``.
    options : Options, mapping, or None, optional
        Base engine configuration carried the 3.0-safe way -- an
        :class:`~infomap.Options` instance or a mapping. Any bare keyword below
        (and an explicit ``trials`` / ``num_trials``) takes precedence.
    trials : int, optional
        Number of independent trials; the best solution is kept. Convenience
        alias for the ``num_trials`` Infomap option (matching
        :func:`~infomap.find_igraph_communities`). Pass ``trials`` or
        ``num_trials``, not both; if neither is given the engine default
        ``num_trials=1`` applies -- raise it for research runs.
    node_id, layer_id : str, optional
        .. deprecated:: 2.16
            The pre-2.16 spellings of ``node_id_attribute`` and
            ``layer_id_attribute``; they emit a :class:`DeprecationWarning`
            and leave in 3.0.
    module_attribute : str, optional
        If set, write each node's module id back to this node attribute on
        ``g``.
    flow_attribute : str, optional
        If set, write each node's flow back to this node attribute on ``g``.
    meta_attribute : str, optional
        Node attribute to read categorical metadata from, for use with the
        meta-data map equation. Values are encoded to integers in first-seen
        order and set as Infomap metadata; nodes with missing values are
        skipped. Raises :class:`ValueError` if the attribute is not set on
        any node.
    initial_partition : mapping, optional
        Initial module assignment passed to :meth:`infomap.Infomap.run`.
        Keys may use the original NetworkX node labels.
    **infomap_options
        Engine options passed to :class:`infomap.Infomap`. The engine is quiet
        by default; call ``infomap.enable_log()`` for the log. Prefer carrying
        non-common options via the ``options=`` argument above (the 3.0-safe
        path).

    Returns
    -------
    list of set
        A partition of ``g.nodes`` grouped by top-level Infomap module. This is
        the list-of-sets shape NetworkX's own community functions return (e.g.
        ``networkx.community.louvain_communities``), which also keeps it drop-in
        for a NetworkX ``community`` backend. The igraph counterpart
        :func:`~infomap.find_igraph_communities` instead returns an
        ``igraph.VertexClustering`` -- each finder returns its ecosystem's
        idiomatic partition type, so the shape differs by design.

    Raises
    ------
    ValueError
        If both ``trials`` and ``num_trials`` are passed.
    """
    if trials is not None and "num_trials" in infomap_options:
        raise ValueError("Pass only one of `trials` and `num_trials`.")

    if not hasattr(g, "nodes"):
        # An igraph.Graph (has .vs/.vcount() but no .nodes view) is the common
        # mix-up. It has a dedicated entry point because its partition shape
        # differs: find_igraph_communities returns an igraph.VertexClustering,
        # not a list[set]. Steer there instead of failing on ``len(g.nodes)``.
        hint = ""
        if hasattr(g, "vs") and hasattr(g, "vcount"):
            hint = " For an igraph.Graph, use infomap.find_igraph_communities(g)."
        raise TypeError(
            "find_communities expects a networkx graph (with a `.nodes` view)." + hint
        )

    from .._renamed import renamed_keyword

    node_id_attribute = renamed_keyword(
        "find_communities",
        new_name="node_id_attribute",
        new_value=node_id_attribute,
        old_name="node_id",
        old_value=node_id,
        default="node_id",
    )
    layer_id_attribute = renamed_keyword(
        "find_communities",
        new_name="layer_id_attribute",
        new_value=layer_id_attribute,
        old_name="layer_id",
        old_value=layer_id,
        default="layer_id",
    )
    if len(g.nodes) == 0:
        # No engine is built for an empty graph, so the constructor's merge --
        # which is where a removed field typed here is normally announced --
        # never runs. Announce it before returning, so the notice does not
        # depend on the input's size (#915).
        _announce_removed_fields(options, infomap_options)
        return []

    # The options= carrier goes through as the base configuration and the
    # caller's bare keyword arguments override it (Infomap()'s own merge rule),
    # with the `trials` alias applied on top. num_trials is left to the engine
    # default (1), matching infomap.run().
    engine_options = dict(infomap_options)
    if trials is not None:
        engine_options["num_trials"] = trials

    infomap, _, node_mapping = _run_networkx(
        g,
        weight=weight,
        node_id=node_id_attribute,
        layer_id=layer_id_attribute,
        multilayer_inter_intra_format=multilayer_inter_intra_format,
        initial_partition=initial_partition,
        meta_attribute=meta_attribute,
        options=options,
        **engine_options,
    )

    _set_networkx_node_attributes(
        g,
        infomap,
        node_mapping,
        module_attribute,
        flow_attribute,
    )
    return _communities_from_infomap(infomap, node_mapping)


def add_networkx_graph(
    infomap: Any,
    g: Any,
    *,
    weight: str | None = "weight",
    node_id: str = "node_id",
    layer_id: str = "layer_id",
    multilayer_inter_intra_format: bool = True,
    meta_attribute: str | None = None,
) -> dict[int, Any]:
    """Add a NetworkX-style graph to an Infomap instance.

    Directedness
    ------------
    Auto-detected from the graph: when ``g.is_directed()`` is true (e.g. an
    ``nx.DiGraph``) and no flow model has been set on the instance, the
    ``directed`` flag is enabled. (The graph-library adapters diverge here:
    networkx and igraph auto-detect via ``is_directed()``; ``add_scipy_sparse_matrix``
    defaults ``directed=False``; ``add_edge_index`` defaults ``directed=True``.)

    Weight parameter
    ----------------
    This adapter names its edge-weight parameter ``weight`` (the edge-data key
    to read; ``None`` treats every edge as weight 1). The other adapters use
    different names: igraph ``edge_weights``, scipy ``weighted`` (a bool),
    edge_index ``edge_weight``.

    MultiGraph / self-loops
    -----------------------
    Parallel edges from an ``nx.MultiGraph``/``nx.MultiDiGraph`` are each
    handed to the engine, where their weights accumulate, and self-loops
    (``g.add_edge(n, n)``) are handed over as they are.
    """
    nodes = list(g.nodes)
    if not nodes:
        return {}

    if g.is_directed():
        infomap._input.note_inferred_flow_model("directed")

    node_map = _label_to_internal_id(nodes)
    node_ids = dict(g.nodes.data(node_id))
    layer_ids = dict(g.nodes.data(layer_id))
    is_state_network = None not in node_ids.values()
    is_multilayer_network = None not in layer_ids.values()

    if is_multilayer_network and not is_state_network:
        raise ValueError(
            f"A multilayer network (every node carries a {layer_id!r} attribute) "
            f"also requires a {node_id!r} attribute on every node to identify the "
            f"physical node each state node maps to; some nodes are missing it."
        )

    phys_map = {}
    if is_state_network:
        phys_labels = [node_ids[node] for node in nodes]
        phys_map = _label_to_internal_id(_stable_unique_labels(phys_labels))

        # Name each physical node by its id in phys_map, not by its label: the
        # two differ whenever the labels were enumerated, which an int first
        # label does not rule out.
        infomap.set_names(
            [(_node_id, str(label)) for label, _node_id in phys_map.items()]
        )

        if is_multilayer_network:
            # Same naming rule as the state-network branch below (#798).
            for state_label, data in g.nodes.data():
                node_name = _state_label_name(state_label, data.get("name"))
                infomap.network.add_multilayer_node(
                    node_map[state_label],
                    data[layer_id],
                    phys_map[data[node_id]],
                    1.0,
                    name=node_name,
                )
        else:
            infomap.add_state_nodes(
                [
                    (
                        node_map[state_label],
                        phys_map[node_ids[state_label]],
                        _state_label_name(state_label, state_name),
                    )
                    for state_label, state_name in g.nodes.data("name")
                ]
            )
    else:
        infomap.add_nodes(
            [
                (node_map[node], _state_label_name(node, name))
                for node, name in g.nodes.data("name")
            ]
        )

    # Whether any edge carried the weight key; the unread-weight warning below
    # only applies when none did.
    weight_seen = weight is None
    if is_multilayer_network and multilayer_inter_intra_format:
        layer_nodes = {
            node: (layer_ids[node], phys_map[node_ids[node]]) for node in nodes
        }
        links = IntraInterLinks()
        for source, target, edge_weight in _weighted_edges(g, weight):
            if edge_weight is _NO_WEIGHT:
                edge_weight = 1.0
            else:
                weight_seen = True
            links.add(layer_nodes[source], layer_nodes[target], edge_weight)
        links.add_to(infomap._input)
    elif is_multilayer_network:
        for source, target, edge_weight in _weighted_edges(g, weight):
            if edge_weight is _NO_WEIGHT:
                edge_weight = 1.0
            else:
                weight_seen = True
            infomap.network.add_multilayer_state_link(
                node_map[source],
                layer_ids[source],
                phys_map[node_ids[source]],
                node_map[target],
                layer_ids[target],
                phys_map[node_ids[target]],
                edge_weight,
            )
    else:
        sources, targets, weights = [], [], []
        for source, target, edge_weight in _weighted_edges(g, weight):
            if edge_weight is _NO_WEIGHT:
                edge_weight = 1.0
            else:
                weight_seen = True
            sources.append(node_map[source])
            targets.append(node_map[target])
            weights.append(edge_weight)
        add_link_columns(infomap._input, sources, targets, weights)

    if not weight_seen:
        _warn_unread_edge_weights(g, weight)

    if meta_attribute is not None:
        encoding = apply_node_meta_data(
            infomap,
            ((node_map[node], value) for node, value in g.nodes.data(meta_attribute)),
        )
        if not encoding:
            raise ValueError(
                f"`meta_attribute` {meta_attribute!r} is not set on any node."
            )

    return {node_id: label for label, node_id in node_map.items()}
