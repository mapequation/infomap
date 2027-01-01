from itertools import islice
from operator import itemgetter

import networkx as nx
import pytest

pytestmark = pytest.mark.fast


def test_iter_physical_on_physical(make_infomap, example_network_path):
    im = make_infomap(num_trials=10)
    im.read_file(str(example_network_path("twotriangles.net")))
    im.run()

    modules = sorted(
        [(node.node_id, node.module_id) for node in im.physical_nodes],
        key=itemgetter(0),
    )
    assert modules == [(1, 1), (2, 1), (3, 1), (4, 2), (5, 2), (6, 2)]


def test_iter_physical_on_states(make_infomap, example_network_path):
    im = make_infomap(num_trials=10)
    im.read_file(str(example_network_path("states.net")))
    im.run()

    modules = sorted(
        [(node.state_id, node.node_id, node.module_id) for node in im.physical_nodes],
        key=itemgetter(0),
    )
    assert modules == [(1, 1, 1), (2, 2, 1), (3, 3, 1), (4, 1, 2), (5, 4, 2), (6, 5, 2)]


def test_iter_physical_reliability(make_infomap, example_network_path):
    for _ in range(100):
        im = make_infomap(num_trials=10)
        im.read_file(str(example_network_path("states.net")))
        im.run()

        modules = [(node.node_id, node.module_id) for node in im.physical_nodes]
        assert modules == [(1, 1), (2, 1), (3, 1), (1, 2), (4, 2), (5, 2)]


def test_state_nodes_of_physical_nodes(make_infomap):
    im = make_infomap(no_infomap=True)
    im.add_state_nodes([(1, 1), (2, 1), (3, 2)])
    im.add_links([(1, 2), (2, 3), (3, 1)])
    im.run()

    nodes = [(node.node_id, tuple(node.state_nodes)) for node in im.physical_nodes]
    assert sorted(nodes) == [(1, (1, 2)), (2, (3,))]
    current = [tuple(node.current().state_nodes) for node in im.physical_nodes]
    assert sorted(current) == [(1, 2), (3,)]
    assert all(len(node.state_nodes) == 0 for node in im.nodes)


def test_the_attributes_of_a_node_are_read_only(make_infomap):
    im = make_infomap(no_infomap=True)
    im.add_multilayer_intra_links([(1, 1, 2), (2, 1, 2)])
    im.run()

    node = next(iter(im.nodes)).current()
    for name in ("node_id", "state_id", "layer_id", "state_nodes"):
        with pytest.raises(AttributeError):
            setattr(node, name, 3)


@pytest.mark.parametrize("network", ["twotriangles.net", "states.net"])
@pytest.mark.parametrize("walk", ["nodes", "physical_nodes", "tree", "physical_tree"])
def test_an_iterator_goes_on_where_it_was_read_to(
    make_infomap, example_network_path, network, walk
):
    im = make_infomap()
    im.read_file(str(example_network_path(network)))
    im.run()

    paths = [node.path for node in getattr(im, walk)]
    iterator = getattr(im, walk)
    assert next(iterator).path == paths[0]
    assert [node.path for node in islice(iterator, 2)] == paths[1:3]
    assert [node.path for node in iterator] == paths[3:]
    assert list(iterator) == []
    assert next(iterator, None) is None
    iterator.stepForward()
    assert iterator.isEnd()


def test_multilevel_modules_on_states(make_infomap, example_network_path):
    im = make_infomap()
    im.read_file(str(example_network_path("states.net")))
    im.run()
    modules = [
        (node, modules)
        for node, modules in im.get_multilevel_modules(states=True).items()
    ]
    assert modules == [(1, (1,)), (2, (1,)), (3, (1,)), (4, (2,)), (5, (2,)), (6, (2,))]


def test_multilevel_modules_on_physical(make_infomap, example_network_path):
    im = make_infomap()
    im.read_file(str(example_network_path("states.net")))
    im.run()
    with pytest.raises(RuntimeError):
        im.get_multilevel_modules(states=False)


def test_iter_nodes_with_no_infomap_on_networkx_graph(make_infomap):
    graph = nx.Graph()
    graph.add_edges_from([(1, 2), (1, 3), (2, 3), (3, 4), (4, 5)])

    im = make_infomap(no_infomap=True)
    im.add_networkx_graph(graph)
    im.run()

    nodes = [(node.node_id, node.data.flow) for node in im.nodes]
    assert nodes == [
        (3, 0.3),
        (1, 0.2),
        (2, 0.2),
        (4, 0.2),
        (5, 0.1),
    ]
