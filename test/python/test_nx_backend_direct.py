"""The NetworkX backend, called without NetworkX's dispatch.

``test_nx_backend.py`` goes through ``nx.community.infomap_communities``, and is skipped for
as long as the installed NetworkX does not have it. The backend is in every wheel before that,
so what does not need the dispatch is tested here.
"""

from __future__ import annotations

from itertools import pairwise

import pytest

nx = pytest.importorskip("networkx")

import infomap  # noqa: E402
from infomap.io.nx_backend import BackendInterface as backend  # noqa: E402

pytestmark = pytest.mark.fast


def _graph(graph_type):
    """Rings of five nodes in groups of four, with a self-loop and an isolated node."""
    G = graph_type()
    for group in range(5):
        for ring in range(4):
            nx.add_cycle(G, [_label(group, ring, i) for i in range(5)], weight=2.0)
            G.add_edge(
                _label(group, ring, 0), _label(group, (ring + 1) % 4, 1), weight=0.5
            )
        G.add_edge(_label(group, 0, 2), _label((group + 1) % 5, 0, 3), weight=0.1)
    G.add_edge(_label(0, 0, 0), _label(0, 0, 0), weight=1.0)
    G.add_node("alone")
    return G


def _label(group, ring, i):
    return f"{group}-{ring}-{i}"


GRAPH_TYPES = [nx.Graph, nx.DiGraph, nx.MultiGraph, nx.MultiDiGraph]


@pytest.mark.parametrize("graph_type", GRAPH_TYPES)
def test_communities_have_the_codelength_of_the_run(graph_type):
    G = _graph(graph_type)

    communities = backend.infomap_communities(G, seed=1, num_trials=3)

    assert nx.community.is_partition(G, communities)
    assert {_label(0, 0, i) for i in range(5)} in communities
    run = infomap.run(G, two_level=True, seed=1, num_trials=3)
    assert backend.map_equation(G, communities) == pytest.approx(run.codelength)
    assert backend.map_equation(G, [{node} for node in G]) > run.codelength + 1


@pytest.mark.parametrize("graph_type", GRAPH_TYPES)
def test_every_level_divides_the_one_above(graph_type):
    G = _graph(graph_type)

    levels = list(backend.infomap_partitions(G, seed=1))

    assert len(levels) == 2
    assert all(nx.community.is_partition(G, level) for level in levels)
    for above, below in pairwise(levels):
        assert all(any(part <= whole for whole in above) for part in below)


@pytest.mark.parametrize("G", [nx.Graph(), nx.empty_graph(3), nx.DiGraph()])
def test_a_graph_without_edges_has_every_node_alone(G):
    alone = [{node} for node in G]

    assert backend.infomap_communities(G) == alone
    assert list(backend.infomap_partitions(G)) == [alone]
    assert backend.map_equation(G, alone) == 0.0


def test_what_is_not_a_partition_is_refused():
    with pytest.raises(nx.algorithms.community.quality.NotAPartition):
        backend.map_equation(nx.path_graph(3), [{0, 1}])
    with pytest.raises(ValueError, match="num_trials"):
        backend.infomap_communities(nx.path_graph(3), num_trials=0)
