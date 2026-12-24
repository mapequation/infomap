from __future__ import annotations

from collections.abc import Sequence
from typing import Any

from .._optional import require_scipy_sparse

# No user-facing API: the adapter (add_scipy_sparse_matrix) is reached through
# Network.from_scipy_sparse_matrix / infomap.run(A). Empty __all__ so the
# submodule stops surfacing its plumbing.
__all__: list[str] = []


def _import_sparse() -> Any:
    # Thin delegate kept for backwards compatibility (tests import it); the
    # shared guard lives in infomap._optional.
    return require_scipy_sparse()


def _validate_sparse_matrix(sparse: Any, A: Any) -> Any:
    if not sparse.issparse(A):
        raise ValueError(
            "`A` must be a scipy sparse matrix or sparse array, not a dense array."
        )
    if A.shape[0] != A.shape[1]:
        raise ValueError("`A` must be a square adjacency matrix.")
    return A


def _validate_node_ids(
    node_ids: Sequence[Any] | None, n_nodes: int, *, name: str = "node_ids"
) -> list[Any]:
    if node_ids is None:
        return list(range(n_nodes))

    labels = list(node_ids)
    if len(labels) != n_nodes:
        raise ValueError(f"`{name}` length must match `A.shape[0]`.")
    if len(set(labels)) != len(labels):
        raise ValueError(f"`{name}` values must be unique.")
    return labels


def _validate_weights(coo: Any) -> None:
    import numpy as np

    data = coo.data
    # Checked before the values: a cast to float drops the imaginary part of a
    # complex weight, and a link whose weight is all imaginary with it.
    if data.dtype.kind not in "biuf":
        raise ValueError(f"`A` must hold real numeric weights, not dtype {data.dtype}.")
    if data.size == 0:
        return
    if bool(np.isnan(data).any()):
        raise ValueError("`A` contains NaN weights.")
    if bool((data < 0).any()):
        raise ValueError(
            "`A` contains negative weights, which Infomap does not support."
        )


def _edge_array(coo: Any, *, directed: bool, weighted: bool) -> Any:
    """The links of ``coo`` as one ``(source, target, weight)`` float array.

    Same edges, weights and order as walking ``coo`` entry by entry: stored
    zeros are skipped (so weighted=False agrees with weighted=True, where the
    engine drops zero-weight links). Undirected input is folded to
    ``(min(i, j), max(i, j))``, keeping the larger of the two directions'
    weights, in the order each edge is first seen (the policy of
    ``undirected_edge_items``). Built with NumPy so a large matrix, such as a
    single-cell neighbour graph, loads in one engine call.
    """
    import numpy as np

    keep = coo.data != 0
    rows = coo.row[keep].astype(np.int64)
    cols = coo.col[keep].astype(np.int64)
    weights = coo.data[keep].astype(np.float64)
    if not weighted:
        weights = np.ones_like(weights)
    if not directed and rows.size:
        low = np.minimum(rows, cols)
        high = np.maximum(rows, cols)
        keys = low * np.int64(coo.shape[1]) + high
        _, first, inverse = np.unique(keys, return_index=True, return_inverse=True)
        largest = np.full(first.size, -np.inf)
        np.maximum.at(largest, inverse.reshape(-1), weights)
        order = np.argsort(first, kind="stable")
        rows = low[first[order]]
        cols = high[first[order]]
        weights = largest[order]
    return np.column_stack((rows.astype(np.float64), cols.astype(np.float64), weights))


def add_scipy_sparse_matrix(
    infomap: Any,
    A: Any,
    *,
    directed: bool = False,
    weighted: bool = True,
    node_ids: Sequence[Any] | None = None,
    labels_parameter: str = "node_ids",
) -> dict[int, Any]:
    """Add links and nodes from a SciPy sparse adjacency matrix.

    Directedness
    ------------
    Controlled by the ``directed`` parameter, which defaults to ``False``
    (undirected; ``A[i, j]`` and ``A[j, i]`` are folded together). This default
    differs from the other adapters: networkx and igraph auto-detect via
    ``is_directed()``, and ``add_edge_index`` defaults ``directed=True``.

    Weight parameter
    ----------------
    This adapter names its weight control ``weighted`` -- a bool: when ``True``
    (the default) the matrix values are used as link weights, when ``False``
    every nonzero entry is weight ``1.0``. The other adapters take a named
    column/attribute/array instead: networkx ``weight``, igraph ``edge_weights``,
    edge_index ``edge_weight``.
    """
    sparse = _import_sparse()
    matrix = _validate_sparse_matrix(sparse, A)
    labels = _validate_node_ids(node_ids, matrix.shape[0], name=labels_parameter)
    coo = matrix.tocoo(copy=False)
    coo.sum_duplicates()
    _validate_weights(coo)

    internal_to_label = {index: label for index, label in enumerate(labels)}

    if directed:
        infomap._core.note_inferred_flow_model("directed")

    infomap.add_nodes(
        [
            (internal_id, label) if isinstance(label, str) else internal_id
            for internal_id, label in internal_to_label.items()
        ]
    )
    links = _edge_array(coo, directed=directed, weighted=weighted)
    if links.shape[0]:
        infomap.add_links(links)

    return internal_to_label
