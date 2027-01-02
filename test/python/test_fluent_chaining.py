"""The methods that build a network return ``self``, on Network and on Infomap.

The exception is ``Infomap.remove_link``, which says whether the link existed.
"""

import pytest
from infomap import Infomap, Network

_builders = pytest.mark.parametrize("builder", [Network, Infomap])


@pytest.mark.fast
@_builders
def test_single_layer_methods_return_self(builder, tmp_path):
    path = tmp_path / "links.txt"
    path.write_text("1 2\n")
    net = builder()
    assert net.read_file(path) is net
    assert net.add_node(1) is net
    assert net.add_nodes([2, 3]) is net
    assert net.add_state_node(10, 1) is net
    assert net.add_state_nodes([(11, 2)]) is net
    assert net.set_name(1, "a") is net
    assert net.set_names({2: "b"}) is net
    assert net.add_link(1, 2) is net
    assert net.add_links([(2, 3)]) is net
    assert net.set_meta_data(1, 0) is net
    assert net.remove_links([(1, 2)]) is net


@pytest.mark.fast
@_builders
def test_multilayer_methods_return_self(builder):
    a = builder()
    assert a.add_multilayer_intra_link(1, 1, 2) is a
    assert a.add_multilayer_intra_links([(1, 2, 3)]) is a
    assert a.add_multilayer_inter_link(1, 1, 2) is a
    assert a.add_multilayer_inter_links([(2, 1, 1)]) is a
    b = builder()
    assert b.add_multilayer_link((0, 1), (1, 2)) is b
    assert b.add_multilayer_links([((0, 3), (1, 2))]) is b


@pytest.mark.fast
def test_remove_link_says_if_the_link_existed_on_infomap_only():
    im = Infomap().add_link(3, 4)
    assert im.remove_link(3, 4) is True
    assert im.remove_link(99, 100) is False

    net = Network().add_link(3, 4)
    assert net.remove_link(3, 4) is net
    assert net.num_links == 0


@pytest.mark.fast
def test_network_fluent_chain_builds_and_runs():
    net = (
        Network()
        .add_links([(1, 2), (2, 3), (3, 1), (3, 4), (4, 5), (5, 6), (6, 4)])
        .add_node(7, "isolated-ish")
        .set_name(1, "a")
    )
    assert isinstance(net, Network)
    result = net.run(options={"silent": True, "seed": 1})
    assert result.num_top_modules >= 1


@pytest.mark.fast
def test_infomap_builds_and_runs_without_chaining():
    im = Infomap(silent=True, seed=1)
    im.add_links([(1, 2), (2, 3), (3, 1), (3, 4), (4, 5), (5, 6), (6, 4)])
    im.add_node(7, "isolated-ish")
    im.set_name(1, "a")
    im.run()
    assert im.num_top_modules >= 1
    assert im.get_name(1) == "a"
