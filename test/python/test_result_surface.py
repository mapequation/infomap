"""What a ``Result`` gives, on one network of each kind.

The expected values were written by the readers that ``Infomap`` had in 2.x, so
the ``Result`` also gives what those did.
"""

from __future__ import annotations

import json

import pytest
from infomap import Infomap

pd = pytest.importorskip("pandas")

NETWORKS = ("simple", "nine", "states", "multilayer", "bipartite", "meta")
_FILES = {"simple": "twotriangles.net", "nine": "ninetriangles.net"}
_TRIALS = {"simple": 5, "nine": 10}
SELECTIONS = [("physical", False), ("states", True)]


@pytest.fixture(scope="module")
def surface(test_paths):
    path = test_paths.expected_fixtures / "result_surface.json"
    return json.loads(path.read_text(encoding="utf-8"))


@pytest.fixture(params=NETWORKS)
def case(request, surface, example_network_path):
    """The result of a network and what is expected of it."""
    name = request.param
    im = Infomap(num_trials=_TRIALS.get(name, 1))
    if name == "meta":
        im.add_links([(0, 1), (1, 2), (2, 0), (2, 3), (3, 4), (4, 5), (5, 3)])
        for node_id in range(6):
            im.set_meta_data(node_id, node_id % 2)
    else:
        im.read_file(str(example_network_path(_FILES.get(name, f"{name}.net"))))
    return im.run(), surface[name]


def _flat(value):
    """The scalars in nested lists and tuples, in order."""
    if isinstance(value, (list, tuple)):
        return [scalar for item in value for scalar in (*_flat(item), "end")]
    return [value]


def assert_same(actual, expected):
    actual, expected = _flat(actual), _flat(expected)
    assert len(actual) == len(expected)
    for a, e in zip(actual, expected, strict=True):
        assert a == (
            pytest.approx(e, rel=1e-9, abs=1e-10) if isinstance(e, float) else e
        )


def assert_same_mapping(read, expected):
    """``read()`` gives the mapping, or raises where it has no single answer."""
    if expected is None:
        with pytest.raises(RuntimeError, match="higher-order"):
            read()
    else:
        assert_same(sorted(map(list, read().items())), expected)


def test_scalars(case):
    result, expected = case
    for name, value in expected["scalars"].items():
        assert_same(getattr(result, name), value)
    assert_same(result.codelengths, expected["codelengths"])
    assert result.elapsed_time >= 0


def test_names(case):
    result, expected = case
    assert_same(sorted(map(list, result.names.items())), expected["names"])
    assert_same(sorted(map(list, result.state_names.items())), expected["state_names"])


@pytest.mark.parametrize(("selection", "states"), SELECTIONS)
def test_modules(case, selection, states):
    result, expected = case
    for level in (1, 2, -1):
        assert_same_mapping(
            lambda level=level: result.modules(level, states=states),
            expected[f"modules_{level}_{selection}"],
        )
    assert_same_mapping(
        lambda: result.multilevel_modules(states=states),
        expected[f"multilevel_modules_{selection}"],
    )


@pytest.mark.parametrize(("selection", "states"), SELECTIONS)
def test_nodes(case, selection, states):
    result, expected = case
    nodes = [
        (
            node.node_id,
            node.state_id,
            node.module_id,
            node.layer_id,
            node.child_index,
            node.path,
            node.flow,
        )
        for node in result.nodes(1, states=states)
    ]
    assert_same(nodes, expected[f"nodes_{selection}"])
    assert all(node.depth == len(node.path) for node in result.nodes(states=states))


@pytest.mark.parametrize(("selection", "states"), SELECTIONS)
def test_tree(case, selection, states):
    result, expected = case
    tree = [
        (tuple(node.path), node.module_id, node.depth, node.flow)
        for node in result.tree(1, states=states)
    ]
    assert_same(tree, expected[f"tree_{selection}"])


def test_leaf_modules(case):
    result, expected = case
    modules = [(module.module_id, module.depth) for module in result.leaf_modules()]
    assert_same(modules, expected["leaf_modules"])


def test_links(case):
    result, expected = case
    assert_same(list(result.links()), expected["links"])
    assert_same(list(result.links(data="weight")), expected["links"])
    assert_same(list(result.links(data="flow")), expected["flow_links"])
    with pytest.raises(ValueError, match="weight"):
        list(result.links(data="bogus"))


def test_effective_num_modules(case):
    result, expected = case
    for level, value in expected["effective_num_modules"]:
        assert_same(result.effective_num_modules(level), value)


@pytest.mark.parametrize(("selection", "states"), SELECTIONS)
def test_default_dataframe(case, selection, states):
    result, expected = case
    columns, rows = expected[f"dataframe_{selection}"]
    frame = result.to_dataframe(states=states)
    # The state table of a higher-order network also says which state a row is.
    assert set(columns) <= set(frame.columns)
    assert_same(frame[columns].astype(object).values.tolist(), rows)


_COLUMNS = {
    "node_id": lambda node: node.node_id,
    "state_id": lambda node: node.state_id,
    "module_id": lambda node: node.module_id,
    "community": lambda node: node.module_id,
    "flow": lambda node: node.flow,
    "path": lambda node: node.path,
    "depth": lambda node: node.depth,
    "layer_id": lambda node: node.layer_id,
    "child_index": lambda node: node.child_index,
    "modular_centrality": lambda node: node.modular_centrality,
    "name": lambda node: node.name,
    "state_name": lambda node: node.state_name,
}


@pytest.mark.parametrize("states", [False, True])
@pytest.mark.parametrize("level", [1, 2, -1])
def test_dataframe_columns_are_the_nodes(case, states, level):
    result, _ = case
    frame = result.to_dataframe(list(_COLUMNS), states=states, level=level)
    nodes = list(result.nodes(level, states=states))
    assert list(frame.columns) == list(_COLUMNS)
    for column, read in _COLUMNS.items():
        assert list(frame[column]) == [read(node) for node in nodes], column


def test_dataframe_index_and_sort(case):
    result, _ = case
    plain = result.to_dataframe(["node_id", "community", "flow"])
    frame = result.to_dataframe(
        ["node_id", "community", "flow"], index="node_id", sort=["community", "flow"]
    )
    expected = plain.sort_values(["community", "flow"]).set_index("node_id")
    pd.testing.assert_frame_equal(frame.sort_index(), expected.sort_index())
    assert frame["community"].is_monotonic_increasing
