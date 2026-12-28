from __future__ import annotations

import math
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
    np = require_numpy("hypergraph support")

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
    state_id = 0
    for layer_id, (nodes, edge_weight) in enumerate(
        zip(members, edge_weights, strict=True)
    ):
        can_enter = lazy or len(nodes) > 1
        for node, node_weight in nodes.items():
            if not can_enter:
                if node in placed:
                    continue
                placed.add(node)
            infomap.network.add_multilayer_node(
                state_id,
                layer_id,
                node_map[node],
                edge_weight * node_weight if can_enter else 0.0,
            )
            state_id += 1
        if not nodes or not can_enter:
            continue

        node_ids = np.array([node_map[node] for node in nodes], dtype=np.float64)
        steps = np.tile(np.array(list(nodes.values())), (len(nodes), 1))
        if not lazy:
            np.fill_diagonal(steps, 0.0)
        steps *= edge_weight / steps.sum(axis=1, keepdims=True)

        sources, targets = np.nonzero(steps)
        links = np.empty((sources.size, 4))
        links[:, 0] = layer_id
        links[:, 1] = node_ids[sources]
        links[:, 2] = node_ids[targets]
        links[:, 3] = steps[sources, targets]
        infomap.add_multilayer_intra_links(links)

    return {node_id: label for label, node_id in node_map.items()}
