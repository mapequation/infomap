"""The node methods hand the engine whole columns; the network must be the one
that adding the rows one at a time in input order means: a later name or weight
of a node replaces an earlier one, and a row without one leaves it alone."""

import pytest

pytestmark = pytest.mark.fast


def _snapshot(im):
    # Node weights surface as flow when they are used as flow.
    result = im.run(use_node_weights_as_flow=True, no_infomap=True)
    return (
        im.num_nodes,
        dict(im.names),
        {node.state_id: (node.node_id, node.flow) for node in result.nodes()},
    )


def _flows(weights):
    # A node without a weight has weight 1
    total = sum(weights.values())
    return {
        node_id: (node_id, pytest.approx(weight / total))
        for node_id, weight in weights.items()
    }


MIXED = [(1, "a", 0.5), 2, (1,), (3, "", 3.0), (1, "d"), (2, None, 4.0), (3, "e")]

NODE_INPUTS = [
    # (input, names, weights)
    (range(4), {}, dict.fromkeys(range(4), 1.0)),
    ([(1, "a"), (2, "b"), (1, "c")], {1: "c", 2: "b"}, {1: 1.0, 2: 1.0}),
    (
        [(1, "a", 0.5), (2, "b", 2.0), (1, "c", 1.5)],
        {1: "c", 2: "b"},
        {1: 1.5, 2: 2.0},
    ),
    (MIXED, {1: "d", 3: "e"}, {1: 0.5, 2: 4.0, 3: 3.0}),
    (
        {1: "a", 2: ("b", 2.0), 3: ("", 3.0)},
        {1: "a", 2: "b"},
        {1: 1.0, 2: 2.0, 3: 3.0},
    ),
]


@pytest.mark.parametrize(("nodes", "names", "weights"), NODE_INPUTS)
def test_add_nodes_reads_the_rows_in_order(make_infomap, nodes, names, weights):
    im = make_infomap()
    im.add_nodes(nodes)
    assert _snapshot(im) == (len(weights), names, _flows(weights))


def test_add_node_reads_the_rows_in_order(make_infomap):
    im = make_infomap()
    for row in MIXED:
        im.add_node(*(row if isinstance(row, tuple) else (row,)))
    names, weights = NODE_INPUTS[3][1:]
    assert _snapshot(im) == (len(weights), names, _flows(weights))


def test_add_state_nodes_reads_the_rows_in_order(make_infomap):
    im = make_infomap()
    im.set_names({1: "A", 2: "B"})
    im.add_state_nodes(
        [
            (10, 1, "x"),
            (11, 1),
            (10, 2, "y", 2.0),
            (20, 2, None, 0.5),
            (21, 3, ""),
            (22, 3, "z", 1.5),
        ]
    )
    im.add_state_nodes({30: 3, 31: 1})
    im.add_state_node(32, 1, "w", 0.25)
    # A state node keeps its first physical node and name, and its last weight
    state_nodes = {
        10: (1, 2.0),
        11: (1, 1.0),
        20: (2, 0.5),
        21: (3, 1.0),
        22: (3, 1.5),
        30: (3, 1.0),
        31: (1, 1.0),
        32: (1, 0.25),
    }
    result = im.run(use_node_weights_as_flow=True, no_infomap=True)
    assert {
        node.state_id: (node.node_id, node.flow) for node in result.nodes(states=True)
    } == {
        state_id: (node_id, pytest.approx(weight / 8.25))
        for state_id, (node_id, weight) in state_nodes.items()
    }
    assert dict(im._core.getStateNames()) == {10: "x", 22: "z", 32: "w"}
    assert dict(im.names) == {1: "A", 2: "B"}


def test_set_names_keeps_the_first_name(make_infomap):
    im = make_infomap()
    im.set_names([(1, "a"), (2, None), (1, "b")])
    im.set_names({3: "c"})
    im.set_name(4, "d")
    assert dict(im.names) == {1: "a", 2: "", 3: "c", 4: "d"}


def test_empty_batches_add_nothing(make_infomap):
    im = make_infomap()
    im.add_nodes([])
    im.add_state_nodes([])
    im.set_names({})
    assert im.num_nodes == 0
    assert dict(im.names) == {}
