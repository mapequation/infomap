"""Every entry point takes the same few options as keywords: the common ones in the
parameter policy. ``Options`` carries them all."""

import inspect

import infomap
import infomap.merge
import pytest
from infomap import Infomap, Network, Result
from infomap._options import _COMMON_TIER_FIELDS

pytestmark = pytest.mark.fast

CARRIERS = {"self", "input", "args", "options", "initial_partition"}
ENTRY_POINTS = [Infomap.__init__, Infomap.run, Network.run, infomap.run]


@pytest.mark.parametrize("entry_point", ENTRY_POINTS, ids=lambda f: f.__qualname__)
def test_named_options_are_the_common_ones(entry_point):
    parameters = inspect.signature(entry_point).parameters.values()
    named = {p.name for p in parameters if p.kind is not p.VAR_KEYWORD}
    assert named - CARRIERS == _COMMON_TIER_FIELDS


@pytest.mark.parametrize("entry_point", ENTRY_POINTS, ids=lambda f: f.__qualname__)
def test_options_are_keyword_only_and_annotated(entry_point):
    signature = inspect.signature(entry_point)
    for name, parameter in signature.parameters.items():
        if name in _COMMON_TIER_FIELDS | {"options"}:
            assert parameter.kind is parameter.KEYWORD_ONLY, name
        if name != "self":
            assert parameter.annotation is not parameter.empty, name
    assert signature.return_annotation in (None, "None", Result, "Result")


def _public_callables():
    for module in (infomap, infomap.merge):
        for name in module.__all__:
            value = getattr(module, name)
            if inspect.isfunction(value):
                yield name, value
            elif inspect.isclass(value) and value.__module__.startswith("infomap."):
                for member, function in inspect.getmembers(value, inspect.isfunction):
                    if not member.startswith("_"):
                        yield f"{name}.{member}", function


def test_flags_are_keyword_only():
    positional = [
        f"{path}({parameter.name}=)"
        for path, function in _public_callables()
        if not function.__module__.endswith("_swig")
        for parameter in inspect.signature(function).parameters.values()
        if parameter.kind is parameter.POSITIONAL_OR_KEYWORD
        and (isinstance(parameter.default, bool) or "bool" in str(parameter.annotation))
    ]
    assert positional == []
