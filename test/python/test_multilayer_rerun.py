"""A multilayer network can be run again with other settings or more links.

The links between the layers are made from the links within them, by settings
such as the relax rate. Each run here is compared with the same run on a new
network, by the flow, the links and the one-level codelength, which do not
depend on the search.
"""

from __future__ import annotations

import pytest
from infomap import InfomapError, Network, Options

pytestmark = pytest.mark.fast

INTRA_LINKS = [
    (1, 1, 2, 1.0),
    (1, 2, 3, 2.0),
    (1, 3, 1, 1.0),
    (2, 1, 4, 3.0),
    (2, 4, 5, 1.0),
    (2, 5, 1, 0.5),
    (2, 1, 2, 1.0),
    (4, 1, 3, 1.0),
    (4, 3, 2, 2.0),
]
MORE_INTRA_LINKS = [(1, 2, 1, 4.0), (4, 5, 1, 1.0), (7, 1, 6, 1.0)]
INTER_LINKS = [(1, 1, 2, 0.5), (2, 1, 1, 2.0)]

SETTINGS = {
    "default": {},
    "relax_all": {"multilayer_relax_rate": 1.0},
    "no_relax": {"multilayer_relax_rate": 0.0},
    "limit": {"multilayer_relax_limit": 1},
    "limit_up": {"multilayer_relax_limit_up": 0},
    "to_self": {"multilayer_relax_to_self": True},
    "jsd": {"multilayer_relax_by_jsd": True, "to_nodes": True},
    "to_nodes": {"to_nodes": True},
    "directed": {"directed": True},
    "outdirdir": {"flow_model": "outdirdir"},
    "no_self_links": {"no_self_links": True},
    "weight_threshold": {"weight_threshold": 1.5},
}


def _network(*link_batches, inter_links=()):
    network = Network()
    for links in link_batches:
        network.add_multilayer_intra_links(links)
    if inter_links:
        network.add_multilayer_inter_links(inter_links)
    return network


def _run(network, settings):
    result = network.run(options=Options(no_infomap=True, **settings))
    nodes = {n.state_id: (n.layer_id, n.node_id) for n in result.nodes(states=True)}
    return {
        "codelength": result.codelength,
        # A state node without links in this run is there from the run before
        "flow": {
            nodes[n.state_id]: n.flow for n in result.nodes(states=True) if n.flow > 0
        },
        "links": {(nodes[s], nodes[t]): w for s, t, w in result.links()},
    }


def _assert_same(run, expected):
    assert run["codelength"] == pytest.approx(expected["codelength"])
    assert run["flow"] == pytest.approx(expected["flow"])
    assert run["links"] == pytest.approx(expected["links"])


@pytest.mark.parametrize("inter_links", [(), INTER_LINKS], ids=["simulated", "given"])
@pytest.mark.parametrize("second", SETTINGS)
@pytest.mark.parametrize("first", SETTINGS)
def test_a_run_does_not_keep_the_settings_of_the_run_before(first, second, inter_links):
    network = _network(INTRA_LINKS, inter_links=inter_links)
    _run(network, SETTINGS[first])

    fresh = _run(_network(INTRA_LINKS, inter_links=inter_links), SETTINGS[second])
    _assert_same(_run(network, SETTINGS[second]), fresh)
    _assert_same(_run(network, SETTINGS[second]), fresh)


@pytest.mark.parametrize("settings", SETTINGS)
def test_links_added_after_a_run_join_the_layers(settings):
    network = _network(INTRA_LINKS)
    _run(network, SETTINGS[settings])
    network.add_multilayer_intra_links(MORE_INTRA_LINKS)

    fresh = _network(INTRA_LINKS, MORE_INTRA_LINKS)
    _assert_same(_run(network, SETTINGS[settings]), _run(fresh, SETTINGS[settings]))


def test_inter_links_added_after_a_run_replace_the_simulated_ones():
    network = _network(INTRA_LINKS)
    _run(network, {})
    network.add_multilayer_inter_links(INTER_LINKS)

    _assert_same(
        _run(network, {}), _run(_network(INTRA_LINKS, inter_links=INTER_LINKS), {})
    )


def test_state_nodes_keep_their_ids():
    network = _network(INTRA_LINKS)

    def state_ids(settings):
        result = network.run(options=Options(**settings))
        return {(n.layer_id, n.node_id): n.state_id for n in result.nodes(states=True)}

    first = state_ids({})
    for settings in SETTINGS.values():
        assert state_ids(settings) == first


def test_settings_that_are_refused_can_be_replaced():
    network = _network(INTRA_LINKS)
    with pytest.raises(InfomapError):
        _run(network, {"regularized": True, "multilayer_relax_limit": 1})

    _assert_same(_run(network, {}), _run(_network(INTRA_LINKS), {}))


def test_links_between_state_nodes_stay():
    # They are summed with the links between the layers, which can then not be made again
    network = _network(INTRA_LINKS)
    network.add_multilayer_link((1, 1), (2, 4), 5.0)
    before = _run(network, {})
    after = _run(network, {"multilayer_relax_rate": 1.0})

    assert after["links"] == before["links"]
    assert before["links"][(1, 1), (2, 4)] > 5.0


def test_the_codelength_of_one_module_follows_the_flow():
    def network():
        states = [(10, 1), (11, 1), (2, 2), (3, 3)]
        links = [(10, 2), (2, 11), (11, 3), (3, 10)]
        return Network().add_state_nodes(states).add_links(links)

    network_to_change = network()
    before = network_to_change.run(directed=True).one_level_codelength
    after = network_to_change.add_link(2, 3, 5.0).run(directed=True)
    fresh = network().add_link(2, 3, 5.0).run(directed=True)

    assert after.one_level_codelength == pytest.approx(fresh.one_level_codelength)
    assert after.one_level_codelength != pytest.approx(before)
