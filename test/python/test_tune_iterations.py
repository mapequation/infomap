"""One more tune iteration never makes the codelength longer.

A run with a higher ``tune_iteration_limit`` repeats the iterations of a run with a
lower one and then goes on. A tune loop can move nodes and still lengthen the code,
so the partition from before has to come back when the tuning as a whole did not
shorten it. The limits start at 2, because a limit of 1 also changes the first pass.
"""

from __future__ import annotations

import numpy as np
import pytest
from infomap import Infomap

LIMITS = range(2, 11)


def random_groups(nodes: int, group_size: int, half_degree: int, seed: int):
    """Equal groups where half of the links go to random nodes."""
    rng = np.random.default_rng(seed)
    sources = np.repeat(np.arange(nodes), half_degree)
    targets = rng.integers(0, nodes, sources.size)
    inside = rng.random(sources.size) >= 0.5
    first = sources // group_size * group_size
    targets[inside] = first[inside] + rng.integers(0, group_size, inside.sum())
    keep = sources != targets
    links = np.sort(np.column_stack([sources[keep], targets[keep]]), axis=1)
    return [(int(a), int(b)) for a, b in np.unique(links, axis=0)]


def codelength(links, seed: int, limit: int) -> float:
    im = Infomap(two_level=True, silent=True, seed=seed, tune_iteration_limit=limit)
    im.add_links(links)
    result = im.run()
    return result.codelength


@pytest.mark.parametrize(
    "network",
    [(200, 20, 1, 1), (400, 10, 1, 5), (100, 5, 1, 6), (200, 20, 1, 14)],
    ids=str,
)
def test_more_tune_iterations_never_end_longer(network):
    links = random_groups(*network)
    for seed in range(1, 6):
        lengths = [codelength(links, seed, limit) for limit in LIMITS]
        assert max(np.diff(lengths)) <= 1e-9, (seed, lengths)
