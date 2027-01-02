"""Guard: the generated Infomap.__init__/run signature block stays present and
in sync with the parameter catalog. The byte-level freshness is enforced by
``scripts/generate_binding_options.py --check`` (wired into
``make test-binding-options-freshness``); this test guards the runtime
invariants.
"""

import inspect
import re
from pathlib import Path

import pytest
from infomap import Infomap
from infomap._options import _OPTION_FIELD_NAMES

FACADE = Path(__file__).resolve().parents[2] / (
    "interfaces/python/src/infomap/_facade.py"
)
BEGIN = "# === BEGIN generated: Infomap option signatures"
END = "# === END generated ==="

NON_OPTION_INIT = {"self", "args", "pretty", "options"}
NON_OPTION_RUN = {"self", "args", "initial_partition", "pretty", "options"}


@pytest.mark.fast
def test_marker_block_present():
    text = FACADE.read_text(encoding="utf-8")
    assert BEGIN in text
    assert END in text
    assert text.index(BEGIN) < text.index(END)


@pytest.mark.fast
def test_init_options_match_catalog():
    params = set(inspect.signature(Infomap.__init__).parameters) - NON_OPTION_INIT
    assert params == set(_OPTION_FIELD_NAMES)


@pytest.mark.fast
def test_run_options_match_catalog():
    params = set(inspect.signature(Infomap.run).parameters) - NON_OPTION_RUN
    assert params == set(_OPTION_FIELD_NAMES)


def test_generated_signatures_are_annotated():
    import inspect

    from infomap import Infomap, Result
    from infomap._options import (  # noqa: F401  (generated aliases)
        FlowModel,
        OutputFormat,
    )

    init_signature = inspect.signature(Infomap.__init__)
    run_signature = inspect.signature(Infomap.run)

    # Every generated parameter carries an annotation (args/self included).
    for signature in (init_signature, run_signature):
        unannotated = [
            name
            for name, parameter in signature.parameters.items()
            if name != "self" and parameter.annotation is inspect.Parameter.empty
        ]
        assert unannotated == []

    assert init_signature.return_annotation is None
    assert run_signature.return_annotation in (Result, "Result")

    # Choice parameters are typed through the generated Literal aliases.
    assert "Literal" in str(run_signature.parameters["flow_model"].annotation)
    assert "Literal" in str(run_signature.parameters["output"].annotation)
    assert run_signature.parameters["num_trials"].annotation is int


def test_docstrings_describe_the_common_options_and_point_to_options():
    from infomap import Infomap

    # Options has the reference of every option. The signature describes only the
    # options that stay on it in 3.0, and says that the others leave.
    doc = inspect.getdoc(Infomap.__init__)
    assert doc is not None
    described = re.findall(r"^(\w+) : ", doc, re.MULTILINE)
    assert described == [
        "args",
        "options",
        "two_level",
        "directed",
        "markov_time",
        "seed",
        "num_trials",
    ]
    assert ".. deprecated:: 2.15" in doc
    assert ":class:`Options`" in doc

    # Infomap.run points back to both, and has no directive of its own.
    assert Infomap.run.__doc__ is not None
    run_doc = " ".join(Infomap.run.__doc__.split())  # collapse wrap for phrase checks
    assert ":class:`Infomap`" in run_doc
    assert "full parameter reference" in run_doc
    assert "regularized :" not in run_doc
    assert ".. deprecated::" not in run_doc
    assert ".. versionchanged::" not in run_doc
