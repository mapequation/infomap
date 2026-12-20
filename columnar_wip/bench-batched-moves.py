#!/usr/bin/env python3
"""Paired benchmark of --inner-parallelization on the columnar two-level search (F88).

    bench-batched-moves.py <out.tsv> old=<binary> new=<binary> [--seeds 20] [--threads 1,8]
                           [--flags "-d -C -2"] [NETWORK ...]

Both binaries must be OPENMP=1 builds: the snapshot's OPENMP=0 binaries run the batched sweeps
on one thread only. Per network, thread count and seed it runs three arms, interleaved, each one
process at -N1:

    old   the old binary, without the flag
    off   the new binary, without the flag (must be the old run: same codelength)
    flag  the new binary, with --inner-parallelization

NETWORK is a file name under networks/columnar-benchmark (default: word_assoc.txt and
web-NotreDame.txt, the two directed networks of the set above the 10 000-unit threshold of the
batched sweeps). Drop -d from --flags to read them as undirected.

Row: network flags threads seed arm codelength total_s optimize_s threads_used
Resumable: rows already in <out.tsv> are skipped. The table goes to stdout, one row per network
and thread count: the flag arm against the old arm on the same seed, as the mean paired change
in codelength with its standard error and the number of seeds on which the flag is shorter, and
the median over the seeds of the flag's total_s and trial_optimize_s over the old arm's on that
seed. The old arm has no parallel region, so a ratio reads as "against the sequential search";
the two runs of a ratio are neighbours in time, which keeps a drifting machine out of it.
"""

import json
import os
import statistics
import subprocess
import sys
import tempfile
from collections import defaultdict

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NETS = os.path.join(R, "networks", "columnar-benchmark")
ARMS = {
    "old": ("old", []),
    "off": ("new", []),
    "flag": ("new", ["--inner-parallelization"]),
}


def run(binary, network, flags, threads, seed, extra):
    with tempfile.TemporaryDirectory() as tmp:
        tj = os.path.join(tmp, "t.json")
        cmd = [
            binary,
            network,
            tmp,
            "-N1",
            "-0",
            "-s",
            str(seed),
            "--num-threads",
            str(threads),
            "--timing-json",
            tj,
            *flags,
            *extra,
        ]
        subprocess.run(cmd, check=True, capture_output=True)
        with open(tj) as fh:
            timing = json.load(fh)
    return (
        repr(timing["trials"][0]["codelength"]),
        timing["timing"]["total_s"],
        timing["timing"]["trial_optimize_s"],
        timing["threads_used"],
    )


def table(rows):
    cell = defaultdict(
        dict
    )  # (network, flags, threads, arm) -> seed -> (codelength, total, optimize)
    for network, flags, threads, seed, arm, bits, total, optimize, _ in rows:
        cell[(network, flags, int(threads), arm)][int(seed)] = (
            float(bits),
            float(total),
            float(optimize),
        )
    out = [
        "| network | search | threads | seeds | bits | shorter in | old = off | time | search time |",
        "|---|---|--:|--:|--:|--:|--:|--:|--:|",
    ]
    for network, flags, threads, arm in sorted(cell):
        if arm != "flag":
            continue
        flag, old, off = (
            cell.get((network, flags, threads, a), {}) for a in ("flag", "old", "off")
        )
        seeds = sorted(set(flag) & set(old))
        if len(seeds) < 2:
            continue
        change = [100 * (flag[s][0] - old[s][0]) / old[s][0] for s in seeds]
        se = statistics.stdev(change) / len(change) ** 0.5
        same = sum(off[s][0] == old[s][0] for s in seeds if s in off)
        ratio = [
            statistics.median(flag[s][i] / old[s][i] for s in seeds) for i in (1, 2)
        ]
        out.append(
            f"| {network} | `{flags}` | {threads} | {len(seeds)} | {statistics.mean(change):+.3f} ± {se:.3f}% "
            f"| {sum(c < 0 for c in change)} of {len(seeds)} | {same} of {len(seeds)} "
            f"| {ratio[0]:.2f}× | {ratio[1]:.2f}× |"
        )
    return "\n".join(out)


def main():
    args, opts, binaries, i = (
        [],
        {"--seeds": "20", "--threads": "1,8", "--flags": "-d -C -2"},
        {},
        1,
    )
    while i < len(sys.argv):
        a = sys.argv[i]
        if a in opts:
            opts[a] = sys.argv[i + 1]
            i += 1
        elif a.startswith(("old=", "new=")):
            binaries[a[:3]] = a[4:]
        else:
            args.append(a)
        i += 1
    if not args or set(binaries) != {"old", "new"}:
        sys.exit(__doc__)
    out, networks = args[0], args[1:] or ["word_assoc.txt", "web-NotreDame.txt"]
    flags = opts["--flags"].split()
    rows = []
    if os.path.exists(out):
        with open(out) as fh:
            rows = [line.rstrip("\n").split("\t") for line in fh]
    done = {tuple(r[:5]) for r in rows}
    with open(out, "a") as fh:
        for name in networks:
            label = os.path.splitext(name)[0]
            for threads in opts["--threads"].split(","):
                for seed in range(1, int(opts["--seeds"]) + 1):
                    for arm, (which, extra) in ARMS.items():
                        key = (label, opts["--flags"], threads, str(seed), arm)
                        if key in done:
                            continue
                        row = [
                            *key,
                            *map(
                                str,
                                run(
                                    binaries[which],
                                    os.path.join(NETS, name),
                                    flags,
                                    threads,
                                    seed,
                                    extra,
                                ),
                            ),
                        ]
                        fh.write("\t".join(row) + "\n")
                        fh.flush()
                        rows.append(row)
    print(table(rows))


if __name__ == "__main__":
    main()
