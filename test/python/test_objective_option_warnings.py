"""Objective options the input's objective does not act on are warned about, not ignored.

``--entropy-corrected`` and ``--preferred-number-of-modules`` are implemented by
``BiasedMapEquation`` only, which the engine selects for ordinary networks. Any input that
selects another objective -- state, multilayer and meta-data here, but also ``--lossy`` on
an ordinary network -- leaves them inert, so those options were accepted,
echoed in the run banner, recorded in the run metadata as active -- and never applied.
``--meta-data`` combined with higher-order input is the mirror case: meta-data wins the
objective dispatch, so that objective scores the network without the physical-node codebook
that makes it a memory network. Both were silent, which read as "applied" (#904).

Inert is a property of the objective that scores the run, not of the input. The columnar
engine (``--columnar``) sums both options as corrections on top of whichever objective the
input selects, so a warning on its runs contradicts the codelength they report. The exception
is ``--no-infomap`` without an input partition: the tree then has no modules, the
object-oriented objective scores it, and the entropy term is as inert there as on that engine.

The same goes for options that need a walk that teleports, several layers, or another option
to act on. They warn only when given, not when they hold their default (#1089).

The assertions go through the routed ``infomap`` logger rather than fd-level capture: it
is the supported way to observe engine output from Python, and it carries the level-0
warnings these tests are about.
"""

from __future__ import annotations

import logging

import pytest
from infomap import Infomap, Result

pytestmark = pytest.mark.fast

ENTROPY_WARNING = "--entropy-corrected has no effect on this run"
PREFERRED_WARNING = "--preferred-number-of-modules has no effect on this run"
# Matched on the opening clause, which names the condition (the two codebooks) rather than
# the outcome. Since #1012 the outcome is engine-dependent -- the columnar core scores both
# codebooks, the objective dispatch scores one -- so the message states the condition and
# what the meta-data objective does, and only that part is stable enough to assert on.
META_CODEBOOKS_WARNING = (
    "--meta-data on higher-order input asks for two independent codebooks"
)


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


def _run_states(initial_partition: dict[int, int] | None = None, **kwargs) -> Result:
    im = Infomap(num_trials=1, **kwargs)
    im.add_state_node(1, 1)
    im.add_state_node(2, 2)
    im.add_state_node(3, 1)
    im.add_state_node(4, 3)
    im.add_link(1, 2)
    im.add_link(2, 3)
    im.add_link(3, 4)
    im.add_link(1, 4)
    return im.run(initial_partition=initial_partition)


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


def test_meta_data_codebooks_warn_on_state_input(engine_messages, tmp_path):
    meta = tmp_path / "const.meta"
    # Every physical node in one meta category, so the meta term is exactly 0 and the run
    # cannot be defended as "the metadata was worth the swap" -- the objective changed for
    # nothing. This is the shape the issue used to demonstrate the swap.
    meta.write_text("1 1\n2 1\n3 1\n", encoding="utf-8")

    _run_states(meta_data=str(meta))

    assert _matching(engine_messages, META_CODEBOOKS_WARNING)


def test_ordinary_input_applies_both_options_silently(engine_messages):
    # The objective for an ordinary network implements both terms, so there is nothing to
    # warn about. Guards against the warnings firing on the runs that are actually correct.
    _run_ordinary(entropy_corrected=True, preferred_number_of_modules=2)

    assert not _matching(engine_messages, ENTROPY_WARNING)
    assert not _matching(engine_messages, PREFERRED_WARNING)


# Each option at a value that moves this network's columnar codelength: the columnar search
# returns one module here, so a preference for one module would be applied and still cost
# nothing.
OBJECTIVE_OPTIONS = [
    pytest.param({"entropy_corrected": True}, ENTROPY_WARNING, id="entropy-corrected"),
    pytest.param(
        {"preferred_number_of_modules": 2},
        PREFERRED_WARNING,
        id="preferred-number-of-modules",
    ),
]


@pytest.mark.parametrize(("option", "warning"), OBJECTIVE_OPTIONS)
def test_columnar_engine_applies_the_option_on_state_input(
    engine_messages, option, warning
):
    # The check used to ask the object-oriented objective even under --columnar, so it
    # warned "has no effect" next to a codelength the option had just changed.
    baseline = _run_states(columnar=True)
    applied = _run_states(columnar=True, **option)

    assert applied.codelength != pytest.approx(baseline.codelength)
    assert not _matching(engine_messages, warning)


@pytest.mark.parametrize(("option", "warning"), OBJECTIVE_OPTIONS)
def test_object_oriented_engine_warning_is_true_on_state_input(
    engine_messages, option, warning
):
    # The other half of the test above, on the same input and the same option values: here
    # the option leaves the codelength where it was, which is what the warning says. Neither
    # test can then pass because the option happens to be inert on this network.
    baseline = _run_states()
    ignored = _run_states(**option)

    assert ignored.codelength == pytest.approx(baseline.codelength)
    assert _matching(engine_messages, warning)


@pytest.mark.parametrize("columnar", [False, True])
def test_only_the_columnar_engine_ignores_the_core_limits(engine_messages, columnar):
    _run_ordinary(
        columnar=columnar,
        core_loop_limit=5,
        core_level_limit=1,
        core_loop_codelength_threshold=1e-6,
    )

    for option in (
        "core-loop-limit",
        "core-level-limit",
        "core-loop-codelength-threshold",
    ):
        warned = _matching(engine_messages, f"--{option} has no effect on this run")
        assert bool(warned) == columnar


# --no-infomap without an input partition scores the tree with no modules. The columnar stack
# cannot hold that, so the object-oriented objective scores it, and there the two options part
# ways: the fallback adds the module-count penalty by hand, but not the entropy term.
def test_columnar_scoring_without_a_partition_warns_about_the_entropy_correction(
    engine_messages,
):
    baseline = _run_states(columnar=True, no_infomap=True)
    ignored = _run_states(columnar=True, no_infomap=True, entropy_corrected=True)

    assert ignored.codelength == pytest.approx(baseline.codelength)
    assert _matching(engine_messages, ENTROPY_WARNING)


def test_columnar_scoring_without_a_partition_applies_the_module_preference(
    engine_messages,
):
    baseline = _run_states(columnar=True, no_infomap=True)
    applied = _run_states(columnar=True, no_infomap=True, preferred_number_of_modules=2)

    assert applied.codelength != pytest.approx(baseline.codelength)
    assert not _matching(engine_messages, PREFERRED_WARNING)


def test_columnar_scoring_of_an_input_partition_applies_the_entropy_correction(
    engine_messages,
):
    # With a partition the tree has modules and the columnar stack scores it: the input decides
    # whether the fallback is reached, not --no-infomap.
    partition = {1: 1, 2: 1, 3: 2, 4: 2}
    baseline = _run_states(partition, columnar=True, no_infomap=True)
    applied = _run_states(
        partition, columnar=True, no_infomap=True, entropy_corrected=True
    )

    assert applied.codelength != pytest.approx(baseline.codelength)
    assert not _matching(engine_messages, ENTROPY_WARNING)


def test_meta_data_on_ordinary_input_is_not_a_codebooks_warning(
    engine_messages, tmp_path
):
    # Meta-data on a first-order network is what MetaMapEquation is for; only the
    # combination with higher-order input silently discards something.
    meta = tmp_path / "ordinary.meta"
    meta.write_text("1 1\n2 1\n3 2\n4 2\n5 2\n", encoding="utf-8")

    _run_ordinary(meta_data=str(meta))

    assert not _matching(engine_messages, META_CODEBOOKS_WARNING)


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
