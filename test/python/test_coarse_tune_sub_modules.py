"""Coarse-tune moves sub-modules, also of modules that are best kept whole.

Coarse-tune splits each module and tries to move the parts between the modules.
The parts are kept also when the module is shorter whole, because the move loop
prices them in the full partition. Without them most modules can only move whole,
and every seed below ends 1.4% or more above the planted codelength.
"""

from __future__ import annotations

import numpy as np
import pytest
from infomap import Infomap

NODES = 1000
GROUPS = 10
GROUP_SIZE = NODES // GROUPS


def planted_groups(*, half_degree: int = 5, mixing: float = 0.5):
    """Equal groups where half of the links go to random nodes."""
    rng = np.random.default_rng(1)
    sources = np.repeat(np.arange(NODES), half_degree)
    targets = rng.integers(0, NODES, sources.size)
    inside = rng.random(sources.size) >= mixing
    first = sources // GROUP_SIZE * GROUP_SIZE
    targets[inside] = first[inside] + rng.integers(0, GROUP_SIZE, inside.sum())
    keep = sources != targets
    links = np.sort(np.column_stack([sources[keep], targets[keep]]), axis=1)
    return [(int(a), int(b)) for a, b in np.unique(links, axis=0)]


def codelength(links, **options) -> float:
    initial_partition = options.pop("initial_partition", None)
    im = Infomap(two_level=True, silent=True, **options)
    im.add_links(links)
    im.run(initial_partition=initial_partition)
    return im.codelength


@pytest.fixture(scope="module")
def links():
    return planted_groups()


@pytest.fixture(scope="module")
def planted_codelength(links):
    planted = {node: node // GROUP_SIZE for node in range(NODES)}
    return codelength(links, no_infomap=True, initial_partition=planted)


@pytest.mark.parametrize("seed", [1, 2, 3, 4])
def test_every_seed_gets_near_the_planted_codelength(links, planted_codelength, seed):
    assert codelength(links, seed=seed) < 1.01 * planted_codelength
