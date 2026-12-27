from __future__ import annotations

import logging

import pytest
from infomap import Infomap, Network, Options, run

pytestmark = pytest.mark.fast

WARNING = "--multilayer-layerwise-start has no effect on this run"
FIRST_ORDER_LINKS = [(1, 2), (2, 3), (3, 1), (3, 4), (4, 5), (5, 6), (6, 4)]


class _ListHandler(logging.Handler):
    def __init__(self) -> None:
        super().__init__(level=logging.DEBUG)
        self.messages: list[str] = []

    def emit(self, record: logging.LogRecord) -> None:
        self.messages.append(record.getMessage())


@pytest.fixture
def engine_messages():
    logger = logging.getLogger("infomap")
    handler = _ListHandler()
    logger.addHandler(handler)
    old_level = logger.level
    logger.setLevel(logging.DEBUG)
    yield handler.messages
    logger.removeHandler(handler)
    logger.setLevel(old_level)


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
        for a, b in FIRST_ORDER_LINKS:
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


# The warnings are read from an Infomap instance: the engine of a Network is silent.
def _warnings(messages: list[str]) -> list[str]:
    return [message for message in messages if WARNING in message]


@pytest.mark.parametrize("layerwise_start", [False, True])
def test_layerwise_start_warns_on_a_first_order_network(
    engine_messages, layerwise_start
):
    im = Infomap(
        seed=123,
        num_trials=1,
        two_level=True,
        options={"multilayer_layerwise_start": layerwise_start},
    )
    for a, b in FIRST_ORDER_LINKS:
        im.add_link(a, b)
    im.run()
    assert len(_warnings(engine_messages)) == (1 if layerwise_start else 0)


@pytest.mark.parametrize(
    ("relax_limit", "warns"),
    [(-1, False), (1, True)],
)
def test_layerwise_start_warns_where_the_links_are_expanded(
    engine_messages, relax_limit, warns
):
    im = Infomap(
        seed=123,
        num_trials=1,
        two_level=True,
        options={
            "multilayer_layerwise_start": True,
            "multilayer_relax_limit": relax_limit,
        },
    )
    for link in _three_layers():
        im.add_multilayer_intra_link(*link)
    im.run()
    assert len(_warnings(engine_messages)) == (1 if warns else 0)
