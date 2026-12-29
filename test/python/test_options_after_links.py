"""Options that act as links are added say so when the links are there already."""

from __future__ import annotations

import warnings

import pytest
from infomap import Infomap, Network, Options, run

pytestmark = pytest.mark.fast

# A self-link and a light link
LINKS = [(1, 1), (1, 2), (2, 3), (3, 1), (3, 4, 0.4), (4, 5), (5, 6), (6, 4)]
OPTIONS = [{"no_self_links": True}, {"weight_threshold": 0.5}]


def _network(links=LINKS):
    network = Network()
    network.add_links(links)
    return network


@pytest.mark.parametrize("option", OPTIONS)
def test_a_built_network_warns(option):
    network = _network()
    with pytest.warns(UserWarning, match="no effect on the links"):
        result = run(network, options=Options(**option))
    assert result.codelength == run(_network()).codelength


@pytest.mark.parametrize("option", OPTIONS)
def test_a_built_infomap_warns(option):
    im = Infomap(silent=True)
    im.add_links(LINKS)
    with pytest.warns(UserWarning, match="no effect on the links"):
        im.run(options=Options(**option))


@pytest.mark.parametrize("option", OPTIONS)
def test_no_warning_when_the_option_was_there_first(option):
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        run(LINKS, options=Options(**option))
        im = Infomap(options=Options(silent=True, **option))
        im.add_links(LINKS)
        im.run(options=Options(**option))


@pytest.mark.parametrize("option", OPTIONS)
def test_no_warning_without_a_link_to_leave_out(option):
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        run(_network([(1, 2), (2, 3), (3, 1)]), options=Options(**option))


@pytest.mark.parametrize("option", OPTIONS)
def test_no_warning_for_links_within_layers(option):
    # Every run adds these to the network with its own options.
    network = Network()
    for layer in (1, 2):
        for link in LINKS:
            network.add_multilayer_intra_link(layer, *link)
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        without = run(network).num_links
        assert run(network, options=Options(**option)).num_links < without


def test_node_limit_warns():
    with pytest.warns(UserWarning, match="node_limit has no effect"):
        run(LINKS, options=Options(node_limit=4))
