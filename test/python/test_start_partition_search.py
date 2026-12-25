"""A run from a start partition searches on from it as from a merge level.

The start modules take the place of the modules that the first pass over the
leaf nodes builds. Moving them under that pass's first-loop rule froze every
start module that another one had joined, so a run that starts from small
pieces ended far above a run from the leaves on sparse networks with large
groups (#1527). Small pieces are the case where the rule matters: a start
partition that is already close to a local optimum merges little.
"""

from __future__ import annotations

import numpy as np
from infomap import Infomap

SEEDS = tuple(range(1, 9))


def large_sparse_groups(n: int, seed: int, *, degree: int = 15, mixing: float = 0.3):
    """``n`` nodes in groups of 500 to 1500, about ``degree`` links each."""
    rng = np.random.default_rng(seed)
    sizes = []
    while sum(sizes) < n:
        sizes.append(min(int(rng.integers(500, 1501)), n - sum(sizes)))
    group = np.repeat(np.arange(len(sizes)), sizes)
    first = np.concatenate([[0], np.cumsum(sizes)[:-1]])
    num_links = n * degree // 2
    sources = rng.integers(0, n, num_links)
    inside = rng.random(num_links) >= mixing
    targets = rng.integers(0, n, num_links)
    own = group[sources[inside]]
    targets[inside] = first[own] + (
        rng.random(inside.sum()) * np.asarray(sizes)[own]
    ).astype(np.int64)
    keep = sources != targets
    return np.unique(
        np.sort(np.column_stack([sources[keep], targets[keep]]), axis=1), axis=0
    )


def pairs_along_links(links, n: int, seed: int):
    """Modules of two linked nodes, from a greedy matching in random link order."""
    rng = np.random.default_rng(seed)
    module = np.full(n, -1)
    next_module = 0
    for a, b in links[rng.permutation(len(links))]:
        if module[a] < 0 and module[b] < 0:
            module[a] = module[b] = next_module
            next_module += 1
    single = module < 0
    module[single] = next_module + np.arange(single.sum())
    return module


def codelength(links, seed: int, start=None) -> float:
    im = Infomap(two_level=True, seed=seed, silent=True)
    im.add_links((int(a), int(b)) for a, b in links)
    if start is not None:
        im.initial_partition = {node: int(module) for node, module in enumerate(start)}
    im.run()
    return im.codelength


def test_start_from_linked_pairs_searches_as_far_as_from_the_leaves():
    n = 3000
    links = large_sparse_groups(n, seed=1)
    start = pairs_along_links(links, n, seed=1)
    from_leaves = np.mean([codelength(links, seed) for seed in SEEDS])
    from_pairs = np.mean([codelength(links, seed, start) for seed in SEEDS])
    # A single seed can differ by 0.15 bits either way, so compare means over eight seeds.
    # Tuning repairs most of what a frozen start loses, so this checks where the run ends
    # and not the first-loop rule by itself.
    assert from_pairs <= from_leaves + 0.03
