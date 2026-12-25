"""The input graph's node labels on a ``Result``.

A graph can label its nodes with any hashable object. The engine works in
integer ids, so the adapters renumber every node whose label is not already
one. ``Result.labels`` is the way back, and the label-keyed readers
(``modules(labels=True)``, ``multilevel_modules(labels=True)``, the ``"label"``
dataframe column, ``TreeNode.label``) apply it.
"""

from __future__ import annotations

import infomap
import pytest
from infomap import Infomap, InfomapError, Network

pytestmark = pytest.mark.fast

nx = pytest.importorskip("networkx")

# Two triangles joined by one link, as (triangle, corner) pairs.
_EDGES = [
    ((0, 0), (0, 1)),
    ((0, 1), (0, 2)),
    ((0, 2), (0, 0)),
    ((1, 0), (1, 1)),
    ((1, 1), (1, 2)),
    ((1, 2), (1, 0)),
    ((0, 2), (1, 0)),
]
_CORNERS = [(0, 0), (0, 1), (0, 2), (1, 0), (1, 1), (1, 2)]


def _graph(labels):
    """The two triangles, with each corner renamed through ``labels``."""
    rename = dict(zip(_CORNERS, labels, strict=True))
    return nx.Graph([(rename[source], rename[target]) for source, target in _EDGES])


def _partition(modules):
    groups = {}
    for key, module_id in modules.items():
        groups.setdefault(module_id, set()).add(key)
    return {frozenset(group) for group in groups.values()}


# Label sets the adapter has to renumber: none of them is a set of node ids.
_RELABELLED = {
    "tuples": _CORNERS,
    "strings": ["a", "b", "c", "d", "e", "f"],
    "floats": [0.5, 1.5, 2.5, 3.5, 4.5, 5.5],
    "negative-ints": [-3, -2, -1, 0, 1, 2],
    "mixed": [1, "a", 2, "b", 3, "c"],
    "frozensets": [frozenset({i}) for i in range(6)],
}


@pytest.mark.parametrize("labels", _RELABELLED.values(), ids=_RELABELLED.keys())
def test_labels_map_every_id_back_to_the_graph_node(labels):
    graph = _graph(labels)
    result = infomap.run(graph, seed=1)

    assert set(result.labels.values()) == set(graph.nodes)
    assert set(result.labels) == set(result.modules())

    by_label = result.modules(labels=True)
    assert set(by_label) == set(graph.nodes)
    assert _partition(by_label) == {frozenset(labels[:3]), frozenset(labels[3:])}
    assert by_label == {
        result.labels[node_id]: module_id
        for node_id, module_id in result.modules().items()
    }
    # The same partition find_communities reports in the graph's labels.
    communities = infomap.find_communities(graph, seed=1)
    assert _partition(by_label) == {frozenset(c) for c in communities}


def test_labels_are_empty_when_the_ids_are_the_labels():
    np = pytest.importorskip("numpy")
    ids = [10, 20, 30, 40, 50, 60]

    from_links = infomap.run([(1, 2), (2, 3), (3, 1)], seed=1)
    from_ints = infomap.run(_graph(ids), seed=1)
    numpy_graph = nx.Graph()
    numpy_graph.add_edges_from(np.array(list(_graph(ids).edges)))
    from_numpy_ints = infomap.run(numpy_graph, seed=1)
    from_dataset = infomap.run(infomap.datasets.two_triangles(), seed=1)

    for result in (from_links, from_ints, from_numpy_ints, from_dataset):
        assert result.labels == {}
        # With no labels to apply, the label-keyed readers return the ids.
        assert result.modules(labels=True) == result.modules()
        assert result.multilevel_modules(labels=True) == result.multilevel_modules()
        assert all(node.label == node.node_id for node in result.nodes())
    assert set(from_ints.modules()) == set(ids)
    assert set(from_numpy_ints.modules()) == set(ids)


def test_a_name_is_not_a_label():
    # The bundled network names its vertices A-F; its node ids stay the labels.
    result = infomap.run(infomap.datasets.two_triangles(), seed=1)

    assert set(result.names.values()) == {"A", "B", "C", "D", "E", "F"}
    assert {node.label for node in result.nodes()} == {1, 2, 3, 4, 5, 6}


def test_modules_takes_names_or_labels_not_both():
    result = infomap.run(infomap.datasets.two_triangles(), seed=1)

    with pytest.raises(ValueError, match="not both"):
        result.modules(names=True, labels=True)


def test_multilevel_modules_and_nodes_use_the_labels():
    result = infomap.run(_graph(_CORNERS), seed=1)

    by_id = result.multilevel_modules()
    by_label = result.multilevel_modules(labels=True)
    assert by_label == {result.labels[node_id]: path for node_id, path in by_id.items()}

    for node in result.nodes():
        assert node.label == result.labels[node.node_id]
        assert node.name == node.node_id  # a tuple label is not a name


def test_dataframe_label_column_holds_the_label_objects():
    pytest.importorskip("pandas")
    result = infomap.run(_graph(_CORNERS), seed=1)

    frame = result.to_dataframe(["node_id", "label", "module_id"])
    assert [result.labels[node_id] for node_id in frame["node_id"]] == list(
        frame["label"]
    )

    indexed = result.to_dataframe(["label", "module_id"], index="label")
    assert (
        indexed.loc[[(0, 0)], "module_id"].item() == result.modules(labels=True)[(0, 0)]
    )
    # Opt-in: the default columns are the ones the 2.x readers have always had.
    assert "label" not in result.to_dataframe().columns


def test_unknown_column_error_lists_label_for_a_result_only():
    pytest.importorskip("pandas")
    im = Infomap(silent=True)
    im.add_links([(0, 1), (1, 2), (2, 0)])
    result = im.run()

    with pytest.raises(ValueError, match="label, layer_id"):
        result.to_dataframe(["missing"])
    with (
        pytest.warns(DeprecationWarning),
        pytest.raises(ValueError, match="Unknown DataFrame column") as excinfo,
    ):
        im.to_dataframe(["missing"])
    assert "label" not in str(excinfo.value)


def test_labels_survive_a_prebuilt_network_and_every_adapter():
    igraph = pytest.importorskip("igraph")
    sparse = pytest.importorskip("scipy.sparse")
    np = pytest.importorskip("numpy")

    from_network = infomap.run(Network.from_networkx(_graph(_CORNERS)), seed=1)
    assert set(from_network.modules(labels=True)) == set(_CORNERS)

    names = ["a", "b", "c"]
    from_igraph = infomap.run(
        igraph.Graph.TupleList([("a", "b"), ("b", "c"), ("c", "a")]), seed=1
    )
    assert set(from_igraph.modules(labels=True)) == set(names)

    matrix = sparse.csr_matrix(np.array([[0, 1, 1], [1, 0, 1], [1, 1, 0]]))
    keys = [("x", 1), ("y", 2), ("z", 3)]
    from_matrix = infomap.run(
        Network.from_scipy_sparse_matrix(matrix, node_labels=keys), seed=1
    )
    assert from_matrix.labels == dict(enumerate(keys))
    assert set(from_matrix.modules(labels=True)) == set(keys)


def test_labels_are_a_snapshot_of_the_run():
    net = Network.from_networkx(_graph(_CORNERS))
    result = infomap.run(net, seed=1)
    expected = dict(enumerate(_CORNERS))
    assert result.labels == expected

    # Neither the caller's copy nor the network's own mapping is the Result's.
    result.labels.clear()
    net.node_id_to_label.clear()
    assert result.labels == expected
    assert set(result.modules(labels=True)) == set(_CORNERS)


def _multilayer_graph():
    """Triangles in two layers that share one physical node."""
    graph = nx.Graph()
    for label, node_id, layer_id in [
        ("a1", 1, 1),
        ("b1", 2, 1),
        ("c1", 3, 1),
        ("a2", 1, 2),
        ("d2", 4, 2),
        ("e2", 5, 2),
    ]:
        graph.add_node(label, node_id=node_id, layer_id=layer_id)
    graph.add_edges_from(
        [
            ("a1", "b1"),
            ("b1", "c1"),
            ("c1", "a1"),
            ("a2", "d2"),
            ("d2", "e2"),
            ("e2", "a2"),
        ]
    )
    return graph


def test_state_graph_labels_apply_to_the_state_nodes():
    graph = _multilayer_graph()
    result = infomap.run(graph, seed=1)

    # The graph's nodes are state nodes, so the labels are keyed by state id.
    assert set(result.labels.values()) == set(graph.nodes)
    by_label = result.modules(states=True, labels=True)
    assert _partition(by_label) == {
        frozenset({"a1", "b1", "c1"}),
        frozenset({"a2", "d2", "e2"}),
    }
    assert result.multilevel_modules(states=True, labels=True).keys() == by_label.keys()
    for node in result.nodes(states=True):
        assert node.label == result.labels[node.state_id]


def test_physical_nodes_of_a_state_graph_keep_their_ids():
    pytest.importorskip("pandas")
    result = infomap.run(_multilayer_graph(), seed=1)

    # Physical node 1 is state nodes "a1" and "a2"; state id 1 is "b1". Looking
    # a physical id up among the state labels would name the wrong node.
    assert result.labels[1] == "b1"
    assert all(node.label == node.node_id for node in result.nodes())
    frame = result.to_dataframe(["node_id", "label"])
    assert list(frame["label"]) == list(frame["node_id"])
    with pytest.raises(InfomapError, match="without states"):
        result.modules(labels=True)


def test_label_keyed_readers_refuse_to_merge_two_nodes():
    # Node 0 is labelled 1, and node 1 has no label, so it keeps its id: 1.
    im = Infomap(silent=True)
    im.add_links([(0, 1), (1, 2), (2, 0)])
    im.node_id_to_label = {0: 1}
    result = im.run()

    assert len(result.modules()) == 3
    with pytest.raises(InfomapError, match="1 of 3 nodes share a key"):
        result.modules(labels=True)
    with pytest.raises(InfomapError, match="share a key"):
        result.multilevel_modules(labels=True)
    # The per-row readers keep both rows, so nothing is lost there.
    assert sorted(node.label for node in result.nodes()) == [1, 1, 2]
