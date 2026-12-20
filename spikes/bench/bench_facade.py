"""End-to-end timings through the public infomap API (same script, any backend)."""

import json
import random
import sys
import time

import infomap
import numpy as np


def best(fn, repeat=3):
    ts = []
    out = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        out = fn()
        ts.append(time.perf_counter() - t0)
    return min(ts), out


rng = random.Random(42)
N, M = 100_000, 500_000
links = [(rng.randrange(N), rng.randrange(N)) for _ in range(M)]
links = [(s, t) for s, t in links if s != t]
arr = np.array(links, dtype=np.uint32)
res = {
    "label": sys.argv[1],
    "backend": [
        m
        for m in sys.modules
        if m.startswith("infomap._")
        and ("swig" in m or "_nb" in m or m.endswith("_infomap"))
    ],
}
kw = {
    "silent": True,
    "two_level": True,
    "seed": 123,
    "num_trials": 1,
    "no_file_output": True,
}


def loop():
    im = infomap.Infomap(**kw)
    add = im.add_link
    for s, t in links:
        add(s, t)
    return im


t, _ = best(loop)
res["add_link_loop_ms"] = t * 1e3


def bulk_list():
    im = infomap.Infomap(**kw)
    im.add_links(links)
    return im


t, _ = best(bulk_list)
res["add_links_list_ms"] = t * 1e3


def bulk_np():
    im = infomap.Infomap(**kw)
    im.add_links(arr)
    return im


t, im = best(bulk_np)
res["add_links_numpy_ms"] = t * 1e3

t0 = time.perf_counter()
im.run()
res["run_s"] = time.perf_counter() - t0
res["codelength"] = im.codelength

t, mods = best(lambda: im.get_modules())
res["get_modules_ms"] = t * 1e3


def walk():
    tot = 0
    for node in im.nodes:
        tot += node.node_id + node.module_id
    return tot


t, tot = best(walk)
res["iterate_nodes_ms"] = t * 1e3
res["walk_checksum"] = tot


def tree():
    n = 0
    for node in im.tree:
        if node.is_leaf:
            n += node.depth
    return n


t, n = best(tree)
res["iterate_tree_ms"] = t * 1e3
try:
    t, df = best(lambda: im.get_dataframe())
    res["get_dataframe_ms"] = t * 1e3
except (AttributeError, ImportError) as e:
    res["get_dataframe_ms"] = f"n/a ({type(e).__name__})"
print(json.dumps(res))
