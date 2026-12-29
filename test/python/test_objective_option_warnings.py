"""Objective options the input's objective does not act on are warned about, not ignored.

``--entropy-corrected`` and ``--preferred-number-of-modules`` are implemented by
``BiasedMapEquation`` only, which the engine selects for ordinary networks. Any input that
selects another objective -- state, multilayer and meta-data here, but also ``--lossy`` on
an ordinary network -- leaves them inert, so those options were accepted,
echoed in the run banner, recorded in the run metadata as active -- and never applied.
``--meta-data`` combined with higher-order input is the mirror case: meta-data wins the
objective dispatch, so the run is scored without the physical-node codebook that makes it
a memory network. Both were silent, which read as "applied" (#904).

The same goes for options that need a walk that teleports, several layers, or another option
to act on. They warn only when given, not when they hold their default (#1089).

The assertions go through the routed ``infomap`` logger rather than fd-level capture: it
is the supported way to observe engine output from Python, and it carries the level-0
warnings these tests are about.
"""

from __future__ import annotations

import logging

import pytest
from infomap import Infomap

pytestmark = pytest.mark.fast

ENTROPY_WARNING = "--entropy-corrected has no effect on this run"
PREFERRED_WARNING = "--preferred-number-of-modules has no effect on this run"
META_PRECEDENCE_WARNING = "--meta-data takes precedence over higher-order input"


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


def _run_states(**kwargs) -> None:
    im = Infomap(num_trials=1, **kwargs)
    im.add_state_node(1, 1)
    im.add_state_node(2, 2)
    im.add_state_node(3, 1)
    im.add_state_node(4, 3)
    im.add_link(1, 2)
    im.add_link(2, 3)
    im.add_link(3, 4)
    im.add_link(1, 4)
    im.run()


def _run_ordinary(**kwargs) -> None:
    im = Infomap(num_trials=1, **kwargs)
    im.add_link(1, 2)
    im.add_link(2, 3)
    im.add_link(1, 3)
    im.add_link(3, 4)
    im.add_link(4, 5)
    im.add_link(5, 3)
    im.run()


def _matching(messages: list[str], needle: str) -> list[str]:
    return [message for message in messages if needle in message]


def test_entropy_correction_warns_on_state_input(engine_messages):
    _run_states(entropy_corrected=True)
    assert _matching(engine_messages, ENTROPY_WARNING)


def test_preferred_number_of_modules_warns_on_state_input(engine_messages):
    _run_states(preferred_number_of_modules=2)
    assert _matching(engine_messages, PREFERRED_WARNING)


def test_meta_data_precedence_warns_on_state_input(engine_messages, tmp_path):
    meta = tmp_path / "const.meta"
    # Every physical node in one meta category, so the meta term is exactly 0 and the run
    # cannot be defended as "the metadata was worth the swap" -- the objective changed for
    # nothing. This is the shape the issue used to demonstrate the swap.
    meta.write_text("1 1\n2 1\n3 1\n", encoding="utf-8")

    _run_states(meta_data=str(meta))

    assert _matching(engine_messages, META_PRECEDENCE_WARNING)


def test_ordinary_input_applies_both_options_silently(engine_messages):
    # The objective for an ordinary network implements both terms, so there is nothing to
    # warn about. Guards against the warnings firing on the runs that are actually correct.
    _run_ordinary(entropy_corrected=True, preferred_number_of_modules=2)

    assert not _matching(engine_messages, ENTROPY_WARNING)
    assert not _matching(engine_messages, PREFERRED_WARNING)


def test_meta_data_on_ordinary_input_is_not_a_precedence_warning(
    engine_messages, tmp_path
):
    # Meta-data on a first-order network is what MetaMapEquation is for; only the
    # combination with higher-order input silently discards something.
    meta = tmp_path / "ordinary.meta"
    meta.write_text("1 1\n2 1\n3 2\n4 2\n5 2\n", encoding="utf-8")

    _run_ordinary(meta_data=str(meta))

    assert not _matching(engine_messages, META_PRECEDENCE_WARNING)


INTRA_LINKS = [
    (layer, source, target)
    for layer in (1, 2)
    for source, target in ((1, 2), (2, 3), (1, 3), (3, 4), (4, 5), (5, 3))
]


def _run_layers(*, inter: bool = False, layers: tuple[int, ...] = (1, 2), **kwargs):
    im = Infomap(num_trials=1, **kwargs)
    for layer, source, target in INTRA_LINKS:
        if layer in layers:
            im.add_multilayer_intra_link(layer, source, target)
    if inter:
        im.add_multilayer_inter_link(1, 3, 2, 1.0)
    im.run()


def _no_effect(messages: list[str]) -> set[str]:
    return {
        message.split("--", 1)[1].split(" ", 1)[0]
        for message in messages
        if "has no effect on this run" in message or "has no effect with the" in message
    }


@pytest.mark.parametrize(
    ("options", "ignored"),
    [
        ({"recorded_teleportation": True}, {"recorded-teleportation"}),
        ({"teleportation_probability": 0.3}, {"teleportation-probability"}),
        ({"to_nodes": True}, {"to-nodes"}),
        ({"to_nodes": True, "flow_model": "rawdir"}, {"to-nodes"}),
        ({"to_nodes": True, "directed": True, "regularized": True}, {"to-nodes"}),
        ({"multilayer_relax_rate": 0.3}, {"multilayer-relax-rate"}),
        ({"multilayer_relax_limit": 1}, {"multilayer-relax-limit"}),
        ({"multilayer_relax_limit_up": 1}, {"multilayer-relax-limit-up"}),
        ({"multilayer_relax_limit_down": 1}, {"multilayer-relax-limit-down"}),
        ({"multilayer_relax_by_jsd": True}, {"multilayer-relax-by-jsd"}),
        ({"multilayer_relax_to_self": True}, {"multilayer-relax-to-self"}),
        ({"assign_to_neighbouring_module": True}, {"assign-to-neighbouring-module"}),
        ({"bipartite_map_equation": True}, {"bipartite-map-equation"}),
        ({"node_type_flipping_rate": 0.1}, {"node-type-flipping-rate"}),
        ({"meta_data_rate": 2.0}, {"meta-data-rate"}),
        ({"meta_data_unweighted": True}, {"meta-data-unweighted"}),
        ({"entropy_correction_strength": 2.0}, {"entropy-correction-strength"}),
        ({"regularization_strength": 2.0}, {"regularization-strength"}),
        ({"variable_markov_damping": 0.5}, {"variable-markov-damping"}),
        ({"variable_markov_min_scale": 2.0}, {"variable-markov-min-scale"}),
        (
            {"preferred_number_of_levels_strength": 2.0},
            {"preferred-number-of-levels-strength"},
        ),
        ({}, set()),
        (
            {
                "directed": True,
                "recorded_teleportation": True,
                "teleportation_probability": 0.3,
                "to_nodes": True,
            },
            set(),
        ),
        ({"entropy_corrected": True, "entropy_correction_strength": 2.0}, set()),
        ({"regularized": True, "regularization_strength": 2.0}, set()),
        ({"variable_markov_time": True, "variable_markov_damping": 0.5}, set()),
    ],
)
def test_given_options_without_effect_warn_on_ordinary_input(
    engine_messages, options, ignored
):
    _run_ordinary(**options)

    assert _no_effect(engine_messages) == ignored


def test_relax_options_apply_when_the_links_between_layers_are_simulated(
    engine_messages,
):
    _run_layers(multilayer_relax_rate=0.3, multilayer_relax_limit=1)
    _run_layers(multilayer_relax_to_self=True)

    assert not _no_effect(engine_messages)


def test_relax_rate_warns_when_the_input_gives_the_links_between_layers(
    engine_messages,
):
    _run_layers(inter=True, multilayer_relax_rate=0.3, multilayer_relax_to_self=True)

    assert _no_effect(engine_messages) == {"multilayer-relax-rate"}


def test_relax_to_self_warns_when_the_input_gives_all_links(engine_messages):
    im = Infomap(num_trials=1, directed=True, multilayer_relax_to_self=True)
    im.add_multilayer_link((1, 1), (1, 2))
    im.add_multilayer_link((1, 2), (2, 2))
    im.add_multilayer_link((2, 2), (1, 1))
    im.run()

    assert _no_effect(engine_messages) == {"multilayer-relax-to-self"}


def test_relax_options_warn_on_a_single_layer(engine_messages):
    _run_layers(layers=(1,), multilayer_relax_rate=0.3, multilayer_relax_to_self=True)

    assert _no_effect(engine_messages) == {
        "multilayer-relax-rate",
        "multilayer-relax-to-self",
    }


def test_assign_to_neighbouring_module_applies_with_an_initial_partition(
    engine_messages,
):
    im = Infomap(num_trials=1, assign_to_neighbouring_module=True)
    im.add_links([(1, 2), (2, 3), (1, 3), (3, 4), (4, 5), (5, 3)])
    im.run(initial_partition={1: 1, 2: 1, 3: 1})

    assert not _no_effect(engine_messages)


def test_engine_emits_something_at_all(engine_messages):
    # The three assertions above are only meaningful if the routed logger is carrying engine
    # output in this environment; an empty stream would make every `not _matching` vacuous.
    _run_ordinary()
    assert engine_messages
