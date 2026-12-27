"""The main search tunes on when a merge level would put every module in one.

On networks with a few large groups and heavy mixing, a merge level can find one
module shorter than the modules it starts from, although the groups are shorter
still. Merging them all ended the search there, because the tune iterations only
run on two or more modules (#1550). The search now keeps the modules and tunes on,
and the run still ends in one module when that is shorter.
"""

from __future__ import annotations

import numpy as np
import pytest
from infomap import Infomap, Result

SEEDS = (1, 2, 3, 4)


def few_large_groups(seed: int, *, n: int = 1250, mixing: float = 0.5):
    """``n`` nodes in groups of 125 to 625, power-law degrees from 10 to 200."""
    rng = np.random.default_rng(seed)
    sizes = []
    while sum(sizes) < n:
        sizes.append(min(int(rng.integers(125, 626)), n - sum(sizes)))
    group = np.repeat(np.arange(len(sizes)), sizes)
    first = np.concatenate([[0], np.cumsum(sizes)[:-1]])
    low, high, gamma = 10.0, 201.0, 2.5
    a, b = low ** (1 - gamma), high ** (1 - gamma)
    degree = np.floor((a + rng.random(n) * (b - a)) ** (1 / (1 - gamma))).astype(
        np.int64
    )
    sources = np.repeat(np.arange(n), degree)
    inside = rng.random(sources.size) >= mixing
    targets = rng.integers(0, n, sources.size)
    own = group[sources[inside]]
    targets[inside] = first[own] + (
        rng.random(inside.sum()) * np.asarray(sizes)[own]
    ).astype(np.int64)
    keep = sources != targets
    return np.unique(
        np.sort(np.column_stack([sources[keep], targets[keep]]), axis=1), axis=0
    )


def run(links, seed: int) -> Result:
    im = Infomap(two_level=True, seed=seed, silent=True)
    im.add_links((int(a), int(b)) for a, b in links)
    return im.run()


def test_search_does_not_stop_at_one_module_above_the_groups():
    links = few_large_groups(seed=2)
    runs = [run(links, seed) for seed in SEEDS]
    best = min(runs, key=lambda result: result.codelength)
    assert best.num_top_modules > 1
    assert best.codelength < best.one_level_codelength - 0.01


def test_network_without_groups_still_ends_in_one_module():
    rng = np.random.default_rng(1)
    links = np.unique(np.sort(rng.integers(0, 2000, (20000, 2)), axis=1), axis=0)
    links = links[links[:, 0] != links[:, 1]]
    for seed in SEEDS[:2]:
        result = run(links, seed)
        assert result.num_top_modules == 1
        # The search can reach one module by itself, with the rounding of its moves
        assert result.codelength == pytest.approx(
            result.one_level_codelength, abs=1e-10
        )
