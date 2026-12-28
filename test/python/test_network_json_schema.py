"""Schema parity tests for the infomap-network v1.0 input format (RFC #645).

The JSON Schema says what the format accepts. Infomap must accept and refuse the
same documents.
"""

from __future__ import annotations

import copy
import json
from pathlib import Path

import infomap
import pytest

SCHEMA_NAME = "infomap-network.schema.json"

_FIXTURE_DIR = Path(__file__).resolve().parents[1] / "fixtures" / "networks" / "json"
_VALID = sorted(_FIXTURE_DIR.glob("*.json"))
_INVALID = sorted((_FIXTURE_DIR / "invalid").glob("*.json"))


def _load(path: Path) -> object:
    return json.loads(path.read_text(encoding="utf-8"))


def test_fixtures_exist() -> None:
    assert _VALID, "expected valid JSON network fixtures"
    assert _INVALID, "expected invalid JSON network fixtures"


@pytest.mark.parametrize("path", _VALID, ids=lambda p: p.name)
def test_valid_fixtures_pass_schema(path: Path, validate_json_schema) -> None:
    validate_json_schema(_load(path), SCHEMA_NAME)


@pytest.mark.parametrize("path", _INVALID, ids=lambda p: p.name)
def test_invalid_fixtures_rejected_by_schema(path: Path, validate_json_schema) -> None:
    with pytest.raises(AssertionError):
        validate_json_schema(_load(path), SCHEMA_NAME)


def test_integral_doubles_accepted_non_integral_rejected(validate_json_schema) -> None:
    """Integer coercion: 10.0 is a valid id, 1.5 is not (RFC integer coercion)."""
    base = {"format": "infomap-network", "version": "1.0"}

    validate_json_schema(
        {**base, "edges": [{"source": 10.0, "target": 11}]}, SCHEMA_NAME
    )
    with pytest.raises(AssertionError):
        validate_json_schema(
            {**base, "edges": [{"source": 1.5, "target": 2}]}, SCHEMA_NAME
        )


@pytest.mark.parametrize(
    "document",
    [
        {"edges": [{"source": 1, "target": 2, "weight": -1.0}]},
        {
            "nodes": [{"id": 1, "weight": -1.0}],
            "edges": [{"source": 1, "target": 2}],
        },
    ],
    ids=["edge", "node"],
)
def test_negative_weights_are_rejected(document: dict, validate_json_schema) -> None:
    base = {"format": "infomap-network", "version": "1.0"}
    with pytest.raises(AssertionError):
        validate_json_schema({**base, **document}, SCHEMA_NAME)


# Values of every JSON type, with the numbers at the edges of what an id can be.
_VALUES = [
    None,
    True,
    "5",
    "",
    5,
    5.0,
    0,
    1.5,
    -1,
    2**31,
    2**32 - 1,
    2**32,
    [],
    [1],
    [1.0, 2],
    [0],
    ["1"],
    [None],
    [[1]],
    {},
]

_EDGES = [{"source": 1, "target": 2}, {"source": 2, "target": 3}]
_HEAD = {"format": "infomap-network", "version": "1.0"}

# One document per kind of network, with the places in it where a value is tried.
_DOCUMENTS = {
    "standard": (
        {**_HEAD, "nodes": [{"id": 1}], "edges": _EDGES},
        ["format", "version", "type", "directed", "multilayer", "nodes", "edges"]
        + ["states", "layers", "comment", "nodes.0", "edges.0"]
        + [f"nodes.0.{key}" for key in ("id", "name", "weight", "meta", "path")]
        + ["nodes.0.label", "nodes.0.comment"]
        + [f"edges.0.{key}" for key in ("source", "target", "weight")]
        + ["edges.0.layers", "edges.0.layer", "edges.0.comment"],
    ),
    "bipartite": (
        {
            **_HEAD,
            "type": "bipartite",
            "bipartiteStartId": 3,
            "edges": [{"source": 1, "target": 7}],
        },
        ["bipartiteStartId"],
    ),
    "state": (
        {
            **_HEAD,
            "type": "state",
            "states": [{"id": id_, "node": 1} for id_ in (1, 2, 3)],
            "edges": _EDGES,
        },
        ["states", "states.2"]
        + [f"states.2.{key}" for key in ("node", "name", "weight", "path", "meta")],
    ),
    "full": (
        {
            **_HEAD,
            "type": "multilayer",
            "edges": [{"layers": [1, 2], "source": 1, "target": 2}],
        },
        ["multilayer", "nodes", "edges.0.layers", "edges.0.source"],
    ),
    "intra": (
        {
            **_HEAD,
            "type": "multilayer",
            "multilayer": "intra",
            "edges": [{"layers": [1], "source": 1, "target": 2}],
        },
        ["edges.0.layers", "edges.0.target", "edges.0.weight"],
    ),
}

# Documents that the schema cannot tell from good ones. They are refused for what
# they mean, not for the type of a value.
_BEYOND_THE_SCHEMA = {
    # A bipartite link must cross the start id.
    ("bipartite", "bipartiteStartId", "0"),
    ("bipartite", "bipartiteStartId", "2147483648"),
    ("bipartite", "bipartiteStartId", "4294967295"),
}


def _with_value(document: dict, place: str, value: object) -> dict:
    document = copy.deepcopy(document)
    *parents, key = [int(k) if k.isdigit() else k for k in place.split(".")]
    target = document
    for parent in parents:
        target = target[parent]
    target[key] = value
    return document


def _schema_accepts(document: object, validate_json_schema) -> bool:
    try:
        validate_json_schema(document, SCHEMA_NAME)
    except AssertionError:
        return False
    return True


def _error_from_infomap(path: Path) -> str | None:
    try:
        infomap.Network.from_file(str(path))
    except (RuntimeError, ValueError) as error:
        return str(error)
    return None


@pytest.mark.parametrize("path", _VALID + _INVALID, ids=lambda p: p.name)
def test_infomap_reads_the_fixtures_the_schema_accepts(path: Path) -> None:
    error = _error_from_infomap(path)
    assert (error is None) == (path in _VALID), error


@pytest.mark.parametrize(
    ("kind", "place"),
    [(kind, place) for kind, (_, places) in _DOCUMENTS.items() for place in places],
)
def test_infomap_accepts_the_values_the_schema_accepts(
    kind: str, place: str, tmp_path: Path, validate_json_schema
) -> None:
    path = tmp_path / "network.json"
    differences = []
    for value in _VALUES:
        document = _with_value(_DOCUMENTS[kind][0], place, value)
        path.write_text(json.dumps(document), encoding="utf-8")
        accepted = _schema_accepts(document, validate_json_schema)
        if (kind, place, json.dumps(value)) in _BEYOND_THE_SCHEMA:
            assert accepted
            accepted = False
        error = _error_from_infomap(path)
        if (error is None) != accepted:
            differences.append((value, f"schema accepts: {accepted}", error))
    assert not differences
