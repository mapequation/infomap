"""Binding-layer micro benchmarks, the same calls against any backend.

usage: python bench_core.py <module exposing InfomapWrapper> [label]
"""

from __future__ import annotations

import importlib
import json
import random
import sys
import time

FLAGS = "--two-level --silent --seed 123 --num-trials 1 --no-file-output"


def best(fn, repeat=5):
    timings = []
    out = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        out = fn()
        timings.append(time.perf_counter() - t0)
    return min(timings), out


def main() -> None:
    module = importlib.import_module(sys.argv[1])
    label = sys.argv[2] if len(sys.argv) > 2 else sys.argv[1]
    Wrapper = module.InfomapWrapper

    rng = random.Random(42)
    n_nodes, n_links = 100_000, 500_000
    src = [rng.randrange(n_nodes) for _ in range(n_links)]
    dst = [rng.randrange(n_nodes) for _ in range(n_links)]
    keep = [i for i in range(n_links) if src[i] != dst[i]]
    src = [src[i] for i in keep]
    dst = [dst[i] for i in keep]
    w = [1.0] * len(src)
    results = {"label": label, "python": sys.version.split()[0], "links": len(src)}

    def scalar_loop():
        im = Wrapper(FLAGS)
        add = im.addLink
        for s, t in zip(src, dst, strict=True):
            add(s, t, 1.0)
        return im

    t, _ = best(scalar_loop, repeat=3)
    results["addLink_loop_ns_per_call"] = t / len(src) * 1e9

    def bulk_lists():
        im = Wrapper(FLAGS)
        im.addLinks(src, dst, w)
        return im

    t, im = best(bulk_lists, repeat=3)
    results["addLinks_lists_ms"] = t * 1e3

    t0 = time.perf_counter()
    im.run("")
    results["run_s"] = time.perf_counter() - t0
    results["codelength"] = im.codelength()

    def scalars():
        f = im.codelength
        for _ in range(200_000):
            f()

    t, _ = best(scalars)
    results["codelength_ns_per_call"] = t / 200_000 * 1e9

    def node_data_lists():
        d = im.getNodeData(1, False)
        return [
            list(d.node_id),
            list(d.state_id),
            list(d.module_id),
            list(d.flow),
            list(d.depth),
            list(d.layer_id),
            list(d.child_index),
            list(d.modular_centrality),
            list(d.path_flat),
            list(d.path_len),
        ]

    t, cols = best(node_data_lists)
    results["getNodeData_to_lists_ms"] = t * 1e3
    results["leaf_nodes"] = len(cols[0])

    t, modules = best(lambda: dict(im.getModules(1, False)))
    results["getModules_dict_ms"] = t * 1e3
    results["modules_checksum"] = (
        sum(k * 31 + v for k, v in modules.items()) % 1_000_003
    )

    def walk_tree():
        total = 0
        it = im.iterTree(1)
        while not it.isEnd():
            node = it.current()
            if node.isLeaf():
                total += it.moduleId() + node.physicalId
            it.stepForward()
        return total

    t, total = best(walk_tree, repeat=3)
    results["iterTree_walk_ms"] = t * 1e3
    results["walk_checksum"] = total
    print(json.dumps(results))


if __name__ == "__main__":
    main()
