"""The public Python API, name by name, against a list that is checked in.

Most of the names on ``InfoNode`` and the iterators come from C++ headers through SWIG,
so a change in ``src/`` can add or remove one without anybody noticing. Here every such
change shows up in the diff of ``public_api.txt``.

After a change that is meant, write the list again and review its diff::

    INFOMAP_UPDATE_PUBLIC_API=1 python -m pytest test/python/test_public_api_snapshot.py
"""

from __future__ import annotations

import difflib
import importlib
import inspect
import os
import pkgutil
from pathlib import Path

import infomap
import pytest

pytestmark = pytest.mark.fast

SNAPSHOT = Path(__file__).with_name("public_api.txt")
UPDATE = "INFOMAP_UPDATE_PUBLIC_API"


def _is_ours(module: str | None) -> bool:
    return (module or "").split(".")[0] == "infomap"


def _parameters(value: object) -> str:
    try:
        parameters = inspect.signature(value).parameters.values()  # type: ignore[arg-type]
    except (TypeError, ValueError):
        return ""
    marks = {inspect.Parameter.VAR_POSITIONAL: "*", inspect.Parameter.VAR_KEYWORD: "**"}
    names = []
    keyword_only = False
    for parameter in parameters:
        if parameter.kind is parameter.VAR_POSITIONAL:
            keyword_only = True
        elif parameter.kind is parameter.KEYWORD_ONLY and not keyword_only:
            names.append("*")
            keyword_only = True
        default = "" if parameter.default is parameter.empty else "="
        names.append(f"{marks.get(parameter.kind, '')}{parameter.name}{default}")
    return f"({', '.join(names)})"


def _describe(value: object) -> str:
    if isinstance(value, (staticmethod, classmethod)):
        return f"{type(value).__name__} {_parameters(value.__func__)}"
    if inspect.isclass(value):
        return "class"
    if inspect.isroutine(value):
        return f"function {_parameters(value)}"
    return "attribute"


def _members(name: str, cls: type) -> list[str]:
    """The public members of a class, leaving out those Python itself gives it."""
    members = {}
    for base in reversed(cls.__mro__):
        if _is_ours(base.__module__):
            members.update(vars(base))
            members.update(
                (field, None) for field in getattr(base, "__annotations__", {})
            )
    return [
        f"{name}.{member}: {_describe(value)}"
        for member, value in members.items()
        if not member.startswith("_")
    ]


def _public_names(module: object) -> list[str]:
    if hasattr(module, "__all__"):
        return list(module.__all__)
    return [
        name
        for name, value in vars(module).items()
        if not name.startswith("_")
        and getattr(value, "__module__", None) == module.__name__  # type: ignore[attr-defined]
    ]


def public_api() -> list[str]:
    names = ["infomap"] + [
        f"infomap.{module.name}"
        for module in pkgutil.iter_modules(infomap.__path__)
        if not module.name.startswith("_")
    ]
    lines = []
    listed: dict[int, str] = {}
    for module_name in names:
        module = importlib.import_module(module_name)
        for name in _public_names(module):
            value = getattr(module, name)
            path = f"{module_name}.{name}"
            if inspect.isclass(value) and _is_ours(value.__module__):
                if id(value) in listed:
                    lines.append(f"{path}: same as {listed[id(value)]}")
                    continue
                listed[id(value)] = path
                lines += _members(path, value)
            lines.append(f"{path}: {_describe(value)}")
    return sorted(set(lines))


def test_the_public_api_is_the_one_checked_in():
    current = public_api()
    if os.environ.get(UPDATE):
        SNAPSHOT.write_text("\n".join(current) + "\n", encoding="utf-8")
    expected = SNAPSHOT.read_text(encoding="utf-8").splitlines()
    changes = [
        line
        for line in difflib.unified_diff(expected, current, lineterm="", n=0)
        if line[0] in "+-" and not line.startswith(("+++", "---"))
    ]
    assert not changes, (
        "The public Python API changed:\n  "
        + "\n  ".join(changes)
        + f"\nIf that is meant, run this test with {UPDATE}=1 and commit public_api.txt."
    )


def test_members_are_listed_with_their_parameters():
    class Node:
        def visible(self, a, *, b=1): ...

        def _hidden(self): ...

    Node.__module__ = "infomap.example"
    assert _members("Node", Node) == ["Node.visible: function (self, a, *, b=)"]
