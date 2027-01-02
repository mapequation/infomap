from __future__ import annotations

import math
from collections import defaultdict
from collections.abc import Iterable, Mapping, Sequence
from collections.abc import Set as AbstractSet
from numbers import Real
from typing import Any

from .._optional import require_numpy
from .networkx import _label_to_internal_id, _stable_unique_labels

# No user-facing API: the adapter (add_hyperedges) is reached through
# Network.from_hyperedges. Empty __all__ so the submodule does not surface its
# plumbing.
__all__: list[str] = []

# Bounds the memory that the links take on their way to the engine
_LINKS_AT_A_TIME = 100_000


def _positive_weight(value: Any, owner: str) -> float:
    if isinstance(value, Real) and not isinstance(value, bool):
        weight = float(value)
        if weight > 0 and math.isfinite(weight):
            return weight
    raise ValueError(f"{owner} must have a positive, finite weight, got {value!r}.")


def _read_members(hyperedge: Any, members: Any) -> dict[Any, float]:
    """The ``{node: node weight}`` of one hyperedge, each node once."""
    if isinstance(members, Mapping):
        return {
            node: _positive_weight(weight, f"Node {node!r} in hyperedge {hyperedge!r}")
            for node, weight in members.items()
        }
    if isinstance(members, (str, bytes)) or not isinstance(members, Iterable):
        raise TypeError(
            f"Hyperedge {hyperedge!r} must be a collection of nodes or a mapping "
            f"of {{node: weight}}, got {members!r}."
        )
    if isinstance(members, AbstractSet):
        # The order of a set of strings differs between processes. The node ids
        # follow the order of the nodes, and the search follows the ids.
        members = sorted(members, key=repr)
    return dict.fromkeys(members, 1.0)


def _read_weights(weights: Any, hyperedges: list[Any], *, keyed: bool) -> list[float]:
    if weights is None:
        return [1.0] * len(hyperedges)
    if isinstance(weights, Mapping):
        if not keyed:
            raise TypeError(
                "`weights` can be a mapping only when `hyperedges` is one. Pass "
                "one weight per hyperedge, in the same order."
            )
        missing = [hyperedge for hyperedge in hyperedges if hyperedge not in weights]
        if missing:
            raise ValueError(f"`weights` has no weight for hyperedge {missing[0]!r}.")
        values: Sequence[Any] = [weights[hyperedge] for hyperedge in hyperedges]
    else:
        values = list(weights)
        if len(values) != len(hyperedges):
            raise ValueError(
                f"`weights` must have one value per hyperedge: got {len(values)} "
                f"weights for {len(hyperedges)} hyperedges."
            )
    return [
        _positive_weight(weight, f"Hyperedge {hyperedge!r}")
        for hyperedge, weight in zip(hyperedges, values, strict=True)
    ]


def _add_links_within(infomap: Any, hyperedges: list[tuple], *, lazy: bool) -> None:
    """Link the nodes of each hyperedge, all of which have the same number of nodes.

    A hyperedge is its layer id, its weight, and the ids and the weights of its
    nodes.
    """
    import numpy as np

    layer_ids, edge_weights, node_ids, node_weights = map(
        np.array, zip(*hyperedges, strict=True)
    )
    # steps[i, j, k] is the weight of the link from node j to node k in hyperedge i
    size = node_ids.shape[1]
    steps = np.repeat(node_weights[:, np.newaxis, :], size, axis=1)
    if not lazy:
        steps[:, np.arange(size), np.arange(size)] = 0.0
    steps *= edge_weights[:, np.newaxis, np.newaxis] / steps.sum(axis=2, keepdims=True)

    links = np.empty((steps.size, 4))
    links[:, 0] = np.repeat(layer_ids, size**2)
    links[:, 1] = np.repeat(node_ids, size)
    links[:, 2] = np.repeat(node_ids, size, axis=0).ravel()
    links[:, 3] = steps.ravel()
    is_link = links[:, 3] != 0.0
    if not is_link.all():
        links = links[is_link]
    infomap.add_multilayer_intra_links(links)


def add_hyperedges(
    infomap: Any,
    hyperedges: Any,
    *,
    weights: Any = None,
    lazy: bool = True,
) -> dict[int, Any]:
    """Add a hypergraph as a multilayer network with one layer per hyperedge.

    The out-weight of each node in a layer is the weight of the hyperedge. With
    relax rate 1 the walker then picks a hyperedge of its node in proportion to
    the hyperedge weights and a node there in proportion to the node weights,
    whichever hyperedge it came through. The engine derives those links between
    the layers itself, so only the links within the hyperedges are stored.

    A state node's teleportation weight is the hyperedge weight times the node
    weight. Those are the visit rates of the lazy walk when no node weight
    depends on the hyperedge, and teleportation then leaves them as they are.
    """
    require_numpy("hypergraph support")

    keyed = isinstance(hyperedges, Mapping)
    if keyed:
        labels = list(hyperedges)
        rows = list(hyperedges.values())
    else:
        rows = list(hyperedges)
        labels = list(range(len(rows)))
    members = [
        _read_members(label, row) for label, row in zip(labels, rows, strict=True)
    ]
    edge_weights = _read_weights(weights, labels, keyed=keyed)

    node_map = _label_to_internal_id(
        _stable_unique_labels(node for nodes in members for node in nodes)
    )
    infomap._input.note_inferred_flow_model("directed")
    infomap.set_names([(node_id, str(label)) for label, node_id in node_map.items()])

    # A walker that has to leave its node never enters a hyperedge with nobody
    # else in it. Such a hyperedge only keeps a node that is in no other one.
    placed = {node for nodes in members if len(nodes) > 1 for node in nodes}
    layer_ids: list[int] = []
    node_ids: list[int] = []
    node_weights: list[float] = []
    linked: defaultdict[int, list[tuple]] = defaultdict(list)
    for layer_id, (nodes, edge_weight) in enumerate(
        zip(members, edge_weights, strict=True)
    ):
        if lazy or len(nodes) > 1:
            ids = [node_map[node] for node in nodes]
            weights_within = list(nodes.values())
            layer_ids += [layer_id] * len(ids)
            node_ids += ids
            node_weights += [edge_weight * weight for weight in weights_within]
            if ids:
                linked[len(ids)].append((layer_id, edge_weight, ids, weights_within))
            continue
        for node in nodes:
            if node not in placed:
                placed.add(node)
                layer_ids.append(layer_id)
                node_ids.append(node_map[node])
                node_weights.append(0.0)
    infomap.network.addMultilayerNodes(
        list(range(len(node_ids))), layer_ids, node_ids, node_weights
    )

    # Hyperedges of one size fit in one array, so NumPy and the engine take many at a time
    for size, same_size in linked.items():
        step = max(1, _LINKS_AT_A_TIME // size**2)
        for start in range(0, len(same_size), step):
            _add_links_within(infomap, same_size[start : start + step], lazy=lazy)

    return {node_id: label for label, node_id in node_map.items()}
