"""The node methods hand the engine whole columns; the network must be the one
the engine's scalar setters build, called once per node in input order."""

import pytest

pytestmark = pytest.mark.fast


def _snapshot(im):
    # Node weights surface as flow when they are used as flow.
    result = im.run(options={"use_node_weights_as_flow": True, "no_infomap": True})
    return (
        im.num_nodes,
        dict(result.names),
        dict(im._core.getStateNames()),
        sorted((node.state_id, node.node_id, node.flow) for node in result.nodes()),
    )


def _scalar_add_nodes(core, rows):
    for node_id, name, weight in rows:
        if name and weight is not None:
            core.addNode(node_id, name, weight)
        elif name:
            core.addNode(node_id, name)
        elif weight is not None:
            core.addNode(node_id, weight)
        else:
            core.addNode(node_id)


NODE_INPUTS = [
    # (input, the same nodes as (node_id, name, weight) rows)
    (range(4), [(i, None, None) for i in range(4)]),
    (
        [(1, "a"), (2, "b"), (1, "c")],
        [(1, "a", None), (2, "b", None), (1, "c", None)],
    ),
    (
        [(1, "a", 0.5), (2, "b", 2.0), (1, "c", 1.5)],
        [(1, "a", 0.5), (2, "b", 2.0), (1, "c", 1.5)],
    ),
    # Mixed rows: a later row without a name or weight must not clear one.
    (
        [(1, "a", 0.5), 2, (1,), (3, "", 3.0), (1, "d"), (2, None, 4.0), (3, "e")],
        [
            (1, "a", 0.5),
            (2, None, None),
            (1, None, None),
            (3, None, 3.0),
            (1, "d", None),
            (2, None, 4.0),
            (3, "e", None),
        ],
    ),
    (
        {1: "a", 2: ("b", 2.0), 3: ("", 3.0)},
        [(1, "a", None), (2, "b", 2.0), (3, None, 3.0)],
    ),
]


@pytest.mark.parametrize(("nodes", "rows"), NODE_INPUTS)
def test_add_nodes_builds_the_scalar_network(make_infomap, nodes, rows):
    batch = make_infomap()
    batch.add_nodes(nodes)
    scalar = make_infomap()
    _scalar_add_nodes(scalar._core, rows)
    assert _snapshot(batch) == _snapshot(scalar)


def test_add_node_builds_the_scalar_network(make_infomap):
    rows = NODE_INPUTS[3][1]
    single = make_infomap()
    for node_id, name, weight in rows:
        single.add_node(node_id, name, weight)
    scalar = make_infomap()
    _scalar_add_nodes(scalar._core, rows)
    assert _snapshot(single) == _snapshot(scalar)


def _scalar_add_state_nodes(core, rows):
    for state_id, node_id, name, weight in rows:
        named = (name,) if name else ()
        weighted = (weight,) if weight is not None else ()
        core.addStateNode(state_id, node_id, *named, *weighted)


def test_add_state_nodes_builds_the_scalar_network(make_infomap):
    # Mixed rows: a later row without a name or weight must not clear one.
    states = [
        (10, 1, "x"),
        (11, 1),
        (10, 2, "y", 2.0),
        (20, 2, None, 0.5),
        (21, 3, ""),
        (22, 3, "z", 1.5),
    ]
    batch = make_infomap()
    batch.set_names({1: "A", 2: "B"})
    batch.add_state_nodes(states)
    batch.add_state_nodes({30: 3, 31: 1})
    batch.add_state_node(32, 1, "w", 0.25)
    scalar = make_infomap()
    scalar._core.addName(1, "A")
    scalar._core.addName(2, "B")
    rows = [(*state, *(None,) * (4 - len(state))) for state in states]
    rows += [(30, 3, None, None), (31, 1, None, None), (32, 1, "w", 0.25)]
    _scalar_add_state_nodes(scalar._core, rows)
    assert _snapshot(batch) == _snapshot(scalar)
    assert dict(batch._core.getStateNames()) == {10: "x", 22: "z", 32: "w"}
    assert batch._core.network().haveStateNodeWeights()


def test_set_names_keeps_the_first_name_like_the_scalar_setter(make_infomap):
    names = [(1, "a"), (2, None), (1, "b")]
    batch = make_infomap()
    batch.set_names(names)
    batch.set_names({3: "c"})
    batch.set_name(4, "d")
    scalar = make_infomap()
    for node_id, name in names + [(3, "c"), (4, "d")]:
        scalar._core.addName(node_id, "" if name is None else name)
    assert (
        dict(batch._core.getNames())
        == dict(scalar._core.getNames())
        == {1: "a", 2: "", 3: "c", 4: "d"}
    )


def test_empty_batches_add_nothing(make_infomap):
    im = make_infomap()
    im.add_nodes([])
    im.add_state_nodes([])
    im.set_names({})
    assert im.num_nodes == 0
    assert dict(im._core.getNames()) == {}
