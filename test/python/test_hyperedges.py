"""``Network.from_hyperedges``: a hypergraph as a multilayer network.

The walk is checked against its definition (Eriksson et al. 2021): from node
``u``, pick one of its hyperedges in proportion to the hyperedge weight, then a
node of that hyperedge in proportion to the node weight.
"""

from __future__ import annotations

from collections import defaultdict

import infomap
import pytest
from infomap import Network, Options

pytestmark = pytest.mark.fast

pytest.importorskip("numpy")

# The schematic hypergraph of the paper (Fig. 1a)
PAPER_HYPEREDGES = {
    "top": {"a": 2, "b": 1, "c": 2},
    "left": {"d": 2, "e": 1, "f": 2},
    "middle": {"c": 2, "f": 2, "g": 1},
    "right": {"i": 2, "h": 1, "g": 2},
    "overlapping": {"i": 2, "h": 1, "g": 1, "j": 2},
}
PAPER_WEIGHTS = {"top": 3, "left": 1, "middle": 2, "right": 3, "overlapping": 3}


def _walk(hyperedges, weights, *, lazy):
    """``{(layer, node): {(layer, node): probability}}`` from the definition."""
    steps = {}
    for source_layer, source in ((i, u) for i, e in enumerate(hyperedges) for u in e):
        row = {}
        incident = [i for i, edge in enumerate(hyperedges) if source in edge]
        total = sum(weights[i] for i in incident)
        for layer in incident:
            nodes = {
                node: weight
                for node, weight in hyperedges[layer].items()
                if lazy or node != source
            }
            for node, weight in nodes.items():
                row[layer, node] = weights[layer] / total * weight / sum(nodes.values())
        steps[source_layer, source] = row
    return steps


def _state_nodes(network, result):
    return {
        node.state_id: (node.layer_id, network.node_id_to_label[node.node_id])
        for node in result.nodes(states=True)
    }


@pytest.mark.parametrize("lazy", [True, False])
def test_links_are_the_walk_on_the_hypergraph(lazy):
    network = Network.from_hyperedges(
        PAPER_HYPEREDGES, weights=PAPER_WEIGHTS, lazy=lazy
    )
    result = network.run(seed=1)

    states = _state_nodes(network, result)
    rows = defaultdict(dict)
    for source, target, weight in result.links():
        rows[states[source]][states[target]] = weight
    expected = _walk(
        list(PAPER_HYPEREDGES.values()), list(PAPER_WEIGHTS.values()), lazy=lazy
    )
    assert rows.keys() == expected.keys()
    for state, row in rows.items():
        total = sum(row.values())
        assert {target: weight / total for target, weight in row.items()} == (
            pytest.approx(expected[state])
        )


@pytest.mark.parametrize(
    ("lazy", "num_links", "codelength"), [(True, 98, 2.35), (False, 68, 2.62)]
)
def test_reproduces_the_paper(lazy, num_links, codelength):
    # The multilayer rows of Table 1
    result = Network.from_hyperedges(
        PAPER_HYPEREDGES, weights=PAPER_WEIGHTS, lazy=lazy
    ).run(seed=1, num_trials=10)

    assert len(list(result.nodes(states=True))) == 16
    assert len(list(result.links())) == num_links
    assert result.num_top_modules == 3
    assert result.codelength == pytest.approx(codelength, abs=0.005)


@pytest.mark.parametrize("teleportation_probability", [0.05, 0.15, 0.5])
def test_visit_rates_do_not_depend_on_teleportation(teleportation_probability):
    # The visit rate of a lazy walk is proportional to the hyperedge weights of
    # the node when all nodes weigh the same
    hyperedges = [["a", "b", "c"], ["c", "d"], ["d", "e", "f"]]
    network = Network.from_hyperedges(hyperedges, weights=[1, 2, 4])
    result = network.run(teleportation_probability=teleportation_probability)

    expected = {
        (layer, node): weight / 19
        for layer, (nodes, weight) in enumerate(zip(hyperedges, [1, 2, 4], strict=True))
        for node in nodes
    }
    states = _state_nodes(network, result)
    assert {
        states[node.state_id]: node.flow for node in result.nodes(states=True)
    } == pytest.approx(expected)


def test_run_options_win_over_those_of_the_hypergraph():
    network = Network.from_hyperedges(PAPER_HYPEREDGES, weights=PAPER_WEIGHTS)

    plain = network.run(seed=1).codelength
    assert infomap.run(network, seed=1).codelength == plain
    assert network.run(options=Options(seed=1)).codelength == plain

    sticky = network.run(seed=1, options=Options(multilayer_relax_rate=0.5))
    assert sticky.codelength < plain
    in_args = network.run(args="--multilayer-relax-rate 0.5", seed=1)
    assert in_args.codelength == pytest.approx(sticky.codelength)
    assert network.run(seed=1).codelength == pytest.approx(plain)


@pytest.mark.parametrize("lazy", [True, False])
def test_links_do_not_depend_on_how_many_are_added_at_a_time(lazy, monkeypatch):
    hyperedges = [["a", "b"], ["b", "c", "d"], ["d"], {"a": 2, "e": 1}, ["e", "c"]]

    def links():
        network = Network.from_hyperedges(hyperedges, lazy=lazy)
        return list(network.run(seed=1).links())

    expected = links()
    monkeypatch.setattr("infomap.io.hyperedges._LINKS_AT_A_TIME", 1)
    assert links() == expected


def test_layers_follow_the_order_of_the_hyperedges():
    network = Network.from_hyperedges({"x": ["a", "b"], "y": [], "z": ["b", "c"]})

    states = _state_nodes(network, network.run())
    assert sorted(states.values()) == [(0, "a"), (0, "b"), (2, "b"), (2, "c")]


def test_labels_become_names_and_integers_stay_ids():
    named = Network.from_hyperedges([["a", "b"], ["b", 3]])
    assert named.node_id_to_label == {0: "a", 1: "b", 2: 3}
    assert {n.node_id: n.name for n in named.run().nodes(states=True)} == {
        0: "a",
        1: "b",
        2: "3",
    }
    assert Network.from_hyperedges([[7, 5], [5, 9]]).node_id_to_label == {
        7: 7,
        5: 5,
        9: 9,
    }


def test_sets_number_the_nodes_in_a_fixed_order():
    network = Network.from_hyperedges([{"c", "a", "b"}, frozenset({"d", "a"})])
    assert network.node_id_to_label == {0: "a", 1: "b", 2: "c", 3: "d"}


def test_a_repeated_node_counts_once():
    once = Network.from_hyperedges([["a", "b"], ["b", "c"]]).run()
    twice = Network.from_hyperedges([["a", "b", "a"], ["b", "c"]]).run()
    assert twice.codelength == once.codelength


def test_a_non_lazy_walker_skips_hyperedges_with_one_node():
    network = Network.from_hyperedges([["a", "b"], ["a"], ["c"]], lazy=False)
    result = network.run()

    states = _state_nodes(network, result)
    flow = {states[node.state_id]: node.flow for node in result.nodes(states=True)}
    assert flow == pytest.approx({(0, "a"): 0.5, (0, "b"): 0.5, (2, "c"): 0.0})


@pytest.mark.parametrize(
    ("hyperedges", "weights", "error", "message"),
    [
        (["ab", "bc"], None, TypeError, "'ab'"),
        ([1, 2], None, TypeError, "collection of nodes"),
        ([["a", "b"]], [1, 2], ValueError, "one value per hyperedge"),
        ([["a", "b"]], {"x": 1}, TypeError, "mapping only when"),
        ({"x": ["a", "b"]}, {"y": 1}, ValueError, "no weight for hyperedge 'x'"),
        ([["a", "b"]], [0], ValueError, "Hyperedge 0 must have a positive"),
        ([["a", "b"]], [float("nan")], ValueError, "Hyperedge 0"),
        ([{"a": 1, "b": -1}], None, ValueError, "Node 'b' in hyperedge 0"),
    ],
)
def test_refuses_malformed_input(hyperedges, weights, error, message):
    with pytest.raises(error, match=message):
        Network.from_hyperedges(hyperedges, weights=weights)


def test_can_relax_by_layer_similarity():
    # Hyperedges relax with rate 1, where the weights of this option divided by zero
    network = Network.from_hyperedges([["a", "b", "c"], ["a", "b", "d"], ["d", "e"]])
    result = network.run(multilayer_relax_by_jsd=True, silent=True)
    assert result.codelength > 0
