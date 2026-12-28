"""Shared array/result helpers for the graph-library adapters.

This module holds the pieces that more than one adapter needs, so the
``scipy`` / ``edge_index`` / ``networkx`` / ``igraph`` adapters stay in sync:

* :func:`fold_undirected` -- the one undirected dedup policy used by the
  ``scipy`` and ``edge_index`` adapters.
* :func:`read_node_labels`, :func:`add_labelled_nodes` and
  :func:`add_link_arrays` -- how those two read the labels and hand their nodes
  and links to the engine, whole columns at a time.
* :func:`community_node_data` -- the single, non-deprecated way the community
  helpers read leaf state nodes back out of a finished run.
* :func:`require_modules` -- the shared "did Infomap actually run?" guard used by
  the export and GraphRAG helpers before they read results.
"""

from __future__ import annotations

import math
from collections.abc import Iterator, Sequence
from itertools import starmap
from typing import Any, NamedTuple

from .._network_input import MAX_NODE_ID
from ..errors import NotRunError


def require_modules(infomap: Any) -> None:
    """Raise if ``infomap`` has no module assignments yet (i.e. has not run)."""
    if not infomap._core.haveModules():
        raise NotRunError(
            "Infomap results are not available. Run Infomap before exporting -- "
            "read the export off the Result that run() returns (e.g. "
            "result = infomap.run(graph); result.to_networkx()), or call "
            "im.run() on the instance first."
        )


def read_node_labels(
    labels: Sequence[Any] | None, num_nodes: int, *, name: str, count: str
) -> list[Any]:
    """One unique label for each node, the node's index when none are given.

    ``name`` is the parameter the labels came in and ``count`` what gives the
    number of nodes, both as the caller of the adapter knows them.
    """
    if labels is None:
        return list(range(num_nodes))

    labels = list(labels)
    if len(labels) != num_nodes:
        raise ValueError(f"`{name}` length must match `{count}`.")
    if len(set(labels)) != len(labels):
        raise ValueError(f"`{name}` values must be unique.")
    return labels


def add_labelled_nodes(infomap: Any, labels: list[Any]) -> None:
    """Add nodes ``0..len(labels) - 1``, named by the labels that are strings."""
    if any(isinstance(label, str) for label in labels):
        infomap.add_nodes(
            (node_id, label if isinstance(label, str) else None)
            for node_id, label in enumerate(labels)
        )
    else:
        infomap.add_nodes(range(len(labels)))


def fold_undirected(sources: Any, targets: Any, weights: Any) -> tuple[Any, Any, Any]:
    """Collapse directed link columns to an undirected edge list.

    Each edge is canonicalised to ``(min(i, j), max(i, j))``, and the **maximum**
    of the weights that meet on an edge is kept. The edges come in the order each
    is first seen. ``weights`` is ``None`` for links that all weigh the same.

    The scipy adapter folds a coo matrix that has already had
    ``sum_duplicates()`` applied, so repeated *same-direction* ``(i, j)``
    entries are summed first and the two directions are then folded keeping the
    max. That "sum within a direction, then max across directions" policy is
    intentional there; an edge index has no such first step.
    """
    import numpy as np

    if not len(sources):
        return sources, targets, weights
    low = np.minimum(sources, targets).astype(np.uint64)
    high = np.maximum(sources, targets).astype(np.uint64)
    # The engine refuses an id of 32 bits or more, so a pair that would not fit
    # in one key goes to it as it is.
    if int(high.max()) > MAX_NODE_ID:
        return sources, targets, weights
    keys = (low << np.uint64(32)) | high
    _, first, inverse = np.unique(keys, return_index=True, return_inverse=True)
    order = np.argsort(first, kind="stable")
    if weights is not None:
        largest = np.full(first.size, -np.inf)
        np.maximum.at(largest, inverse.reshape(-1), weights.astype(np.float64))
        weights = largest[order]
    seen = first[order]
    return low[seen], high[seen], weights


def add_link_arrays(infomap: Any, sources: Any, targets: Any, weights: Any) -> None:
    """Add links given as NumPy columns, ``weights`` ``None`` for unit weights."""
    import numpy as np

    if not len(sources):
        return
    columns = (sources, targets) if weights is None else (sources, targets, weights)
    dtype = np.int64 if weights is None else np.float64
    links = np.empty((len(sources), len(columns)), dtype=dtype)
    for index, column in enumerate(columns):
        links[:, index] = column
    infomap.add_links(links)


class CommunityNode(NamedTuple):
    """A leaf state node read back from a finished run."""

    state_id: int
    module_id: int
    flow: float


def apply_node_meta_data(infomap: Any, id_meta_pairs: Any) -> dict:
    """Set per-node Infomap metadata, encoding arbitrary category values to
    integers (stable first-seen order) so non-integer labels -- cell types,
    string classes -- work directly.

    ``id_meta_pairs`` yields ``(internal_id, raw_category)``; entries whose
    category is ``None`` or NaN are skipped. Returns the ``{raw_category: code}``
    encoding (callers may ignore it -- the meta map equation only uses which
    nodes share a category, not the integer values).
    """
    encoding: dict[Any, int] = {}
    for internal_id, raw in id_meta_pairs:
        if raw is None or (isinstance(raw, float) and math.isnan(raw)):
            continue
        code = encoding.get(raw)
        if code is None:
            code = len(encoding)
            encoding[raw] = code
        infomap.set_meta_data(internal_id, code)
    return encoding


def community_node_data(infomap: Any) -> Iterator[CommunityNode]:
    """Yield ``(state_id, module_id, flow)`` for each leaf state node.

    Reads through the engine core's bulk ``get_node_data(1, True)`` snapshot --
    the same non-deprecated path :mod:`infomap.io.export` uses -- rather than the
    doc-deprecated ``Infomap.nodes`` property. Keeping one convention across the
    integration layer means the community helpers and the exporters agree on how
    results are read.
    """
    table = infomap._core.get_node_data(1, True)
    yield from starmap(
        CommunityNode, zip(table.state_id, table.module_id, table.flow, strict=True)
    )
