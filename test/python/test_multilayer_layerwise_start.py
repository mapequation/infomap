import pytest
from infomap import Network, Options, run

pytestmark = pytest.mark.fast


def _three_layers():
    # Two communities (1,2,3) and (4,5,6) in three layers, weakly bridged.
    links = []
    for layer in (1, 2, 3):
        for a, b in [(1, 2), (2, 3), (1, 3), (4, 5), (5, 6), (4, 6)]:
            links.extend([(layer, a, b, 1.0), (layer, b, a, 1.0)])
        links.extend([(layer, 3, 4, 0.25), (layer, 4, 3, 0.25)])
    return links


def _network():
    net = Network()
    for link in _three_layers():
        net.add_multilayer_intra_link(*link)
    return net


def test_layerwise_start_kwarg_accepted(make_infomap):
    # Raises TypeError if the facade signature was not updated, and the C++
    # parser would reject the rendered flag if the binding were not rebuilt.
    im = make_infomap(multilayer_layerwise_start=True)
    assert im is not None


@pytest.mark.parametrize("relax_rate", [0.0, 0.15, 0.5])
def test_layerwise_start_finds_the_modules_of_the_default_search(relax_rate):
    def result(layerwise_start):
        return run(
            _network(),
            options=Options(
                multilayer_relax_rate=relax_rate,
                multilayer_layerwise_start=layerwise_start,
            ),
            seed=123,
            num_trials=5,
            two_level=True,
        )

    default = result(False)
    layerwise = result(True)

    def partition(res):
        modules = {}
        for node in res.nodes(states=True):
            modules.setdefault(node.module_id, set()).add((node.layer_id, node.node_id))
        return sorted(sorted(members) for members in modules.values())

    assert partition(layerwise) == partition(default)
    assert layerwise.codelength == pytest.approx(default.codelength, abs=1e-10)


def test_layerwise_start_changes_nothing_on_a_first_order_network():
    def result(layerwise_start):
        net = Network()
        for a, b in [(1, 2), (2, 3), (3, 1), (3, 4), (4, 5), (5, 6), (6, 4)]:
            net.add_link(a, b)
        return run(
            net,
            options=Options(multilayer_layerwise_start=layerwise_start),
            seed=123,
            two_level=True,
        )

    default = result(False)
    layerwise = result(True)
    assert dict(layerwise.modules()) == dict(default.modules())
    assert layerwise.codelength == default.codelength
