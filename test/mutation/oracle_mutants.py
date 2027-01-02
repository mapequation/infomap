#!/usr/bin/env python3
"""Count how many hand-made faults in the map equation and flow code the oracle tests kill.

A one-off measure of oracle strength (#1261). Each mutant is a small textual
change to an objective, a flow model or the set-up of a search: a sign flip, an
off-by-one, a dropped term or a wrong log base. For each one the script applies
it, builds with the invariants on (INFOMAP_CHECK_INVARIANTS, as in debug builds),
runs the oracle tests, and restores the source. A mutant is killed when a test
fails or the build fails.

There are two suites. The Python one is the reference codelength and flow oracles
(#1177, #1181), the exhaustive-optimum and metamorphic checks (#1200) and the
pairwise sweep (#1225). They judge what a run returns. The C++ one is the search
oracle (test/cpp/test_search_oracle.cpp), which judges what the search decides by,
and the flow oracle (test/cpp/test_flow_oracle.cpp). A fault in the search does not
show in a result, whose codelength is calculated from the tree, so of the S mutants
only that suite can be expected to kill each.

Run from the repository root in a virtual environment with the test extras:

    python test/mutation/oracle_mutants.py              # every mutant
    python test/mutation/oracle_mutants.py M3 F2        # some of them
    python test/mutation/oracle_mutants.py --suite cpp  # by the C++ oracles alone
    python test/mutation/oracle_mutants.py --slow       # with the slow sweeps
    python test/mutation/oracle_mutants.py --no-invariants  # as release builds

It builds with ccache when it is on PATH, so a mutant recompiles only the files
that include the changed one. The source is restored after each mutant, and at
the end the extension is rebuilt without the checks; it stays serial (OPENMP=0)
until you rebuild it as usual. SIGINT and SIGTERM restore the source before
exiting, SIGKILL does not: check ``git status src`` then. A mutant whose text
is no longer in the source is reported as stale; update or drop it.
"""

from __future__ import annotations

import argparse
import os
import shutil
import signal
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

ORACLE_TESTS = [
    "test/python/test_reference_codelength.py",
    "test/python/test_reference_flow.py",
    "test/python/test_exhaustive_optimum.py",
    "test/python/test_metamorphic.py",
    "test/python/test_pairwise_options.py",
]

# Messages of the C++ invariant checks, to tell their kills from the oracles'.
INVARIANT_MARKS = ("Flow invariant violated", "is a bug in")


@dataclass(frozen=True)
class Mutant:
    key: str
    path: str
    old: str
    new: str
    what: str


MAPEQ = "src/objective/MapEquation.h"
MAPEQ_BASE = "src/objective/MapEquationBase.cpp"
MEM = "src/objective/MemMapEquation.cpp"
REGULARIZED_MEM = "src/objective/RegularizedMemoryMapEquation.cpp"
META = "src/objective/MetaMapEquation.cpp"
ENTROPY = "src/objective/BiasedMapEquation.cpp"
BASE_H = "src/objective/MapEquationBase.h"
OPTIMIZER = "src/search/tree/Optimizer.cpp"
SEARCH = "src/search/PartitionSearch.cpp"
LEAF_NODES = "src/search/LeafNodes.cpp"
FLOW = "src/flow/LinkFlow.cpp"
FLOW_DIRECTED = "src/flow/DirectedFlow.cpp"
FLOW_WORKSPACE = "src/flow/FlowWorkspace.cpp"
FLOW_OUTPUT = "src/flow/FlowOutput.cpp"
FLOW_REGULARIZED = "src/flow/RegularizedFlow.cpp"
FLOW_REGULARIZED_MEMORY = "src/flow/RegularizedMemoryFlow.cpp"
FLOW_REGULARIZED_MULTILAYER = "src/flow/RegularizedMultilayerFlow.cpp"
NETWORK_FLOW = "src/flow/NetworkFlow.h"
LAYERS = "src/network/MultilayerExpansion.cpp"

MUTANTS = [
    # MapEquation
    Mutant(
        "M1",
        MAPEQ_BASE,
        "(node.data.flow / totalParentFlow); });\n  indexLength -= infomath::plogp(parentExit / totalParentFlow);\n",
        "(node.data.flow / totalParentFlow); });\n",
        "leaf module codebook: drop the exit codeword",
    ),
    Mutant(
        "M2",
        MAPEQ_BASE,
        "return infomath::plogp(totalCodewordUse) - sumEnterLogEnter - infomath::plogp(parentExit);",
        "return infomath::plogp(totalCodewordUse) - sumEnterLogEnter + infomath::plogp(parentExit);",
        "module of modules codebook: flip the sign of the exit term",
    ),
    Mutant(
        "M3",
        MAPEQ_BASE,
        "  enterFlow += exitNetworkFlow;\n",
        "",
        "index codebook: drop the network exit flow from its use rate",
    ),
    Mutant(
        "M4",
        MAPEQ_BASE,
        "  enterFlow += exitNetworkFlow;\n  enterFlow_log_enterFlow = infomath::plogp(enterFlow);\n}",
        "  enterFlow += exitNetworkFlow;\n  enterFlow_log_enterFlow = enterFlow * std::log(enterFlow);\n}",
        "index codebook use rate: natural log instead of log2",
    ),
    Mutant(
        "M5",
        MAPEQ,
        " - (change.exitLogExit + newChange.exitLogExit)",
        " + (change.exitLogExit + newChange.exitLogExit)",
        "move delta: flip the sign of the exit term",
    ),
    Mutant(
        "M6",
        MAPEQ_BASE,
        "return sum + infomath::plogp(node.data.flow); }",
        "return sum + infomath::plogp(node.data.enterFlow); }",
        "leaf entropy term: enter flow instead of node flow",
    ),
    Mutant(
        "M7",
        MAPEQ,
        "  newModule.exitFlow -= deltaEnterExitNewModule;\n",
        "  newModule.exitFlow += deltaEnterExitNewModule;\n",
        "move update: flip the sign of the new module's exit flow change",
    ),
    # MemMapEquation
    Mutant(
        "Mem1",
        MEM,
        "(node.sumFlowFromM2Node / totalParentFlow);\n  indexLength -= infomath::plogp(parentExit / totalParentFlow);\n",
        "(node.sumFlowFromM2Node / totalParentFlow);\n",
        "leaf module codebook: drop the exit codeword",
    ),
    Mutant(
        "Mem2",
        MEM,
        "  codelength -= delta_nodeFlow_log_nodeFlow;\n",
        "  codelength += delta_nodeFlow_log_nodeFlow;\n",
        "move update: flip the sign of the physical-node entropy change",
    ),
    Mutant(
        "Mem3",
        MEM,
        "for (unsigned int i = 0; i < m_numPhysicalNodes; ++i) {\n    const ModuleToMemNodes&",
        "for (unsigned int i = 0; i + 1 < m_numPhysicalNodes; ++i) {\n    const ModuleToMemNodes&",
        "physical-node entropy: skip the last physical node (off by one)",
    ),
    Mutant(
        "Mem4",
        MEM,
        "  return deltaL - deltaOfPhysicalNodes(oldModuleDelta, newModuleDelta);\n",
        "  return deltaL;\n",
        "move delta: drop the physical-node entropy change",
    ),
    # MetaMapEquation
    Mutant(
        "Meta1",
        META,
        "return codelength + metaCodelength * metaDataRate;",
        "return codelength + metaCodelength;",
        "total codelength: drop the meta data rate",
    ),
    Mutant(
        "Meta2",
        META,
        "collection.add(static_cast<unsigned int>(extras.metaData[0]), weightByFlow ? node.data.flow : 1.0 / m_numNodesOfNetwork);",
        "collection.add(static_cast<unsigned int>(extras.metaData[0]), 1.0 / m_numNodesOfNetwork);",
        "meta data of a node: always unweighted",
    ),
    Mutant(
        "Meta3",
        META,
        "return oldModuleCodelengthWithoutNode + calcModuleCodelengthWith(newModule, current, 1)\n",
        "return oldModuleCodelengthWithoutNode + m_moduleMeta[newModule].codelength\n",
        "move delta: new module's meta entropy without the moved node",
    ),
    # Flow models
    Mutant(
        "F1",
        FLOW,
        "      if (link.source != link.target) {\n        link.flow *= 2;\n",
        "      if (link.source != link.target) {\n        link.flow *= 1;\n",
        "undirected link flow: count one direction only",
    ),
    Mutant(
        "F2",
        FLOW_DIRECTED,
        "links.addValues(data.nodeTeleportWeights, config.recordedTeleportation);",
        "links.addValues(data.nodeTeleportWeights, !config.recordedTeleportation);",
        "directed teleportation to links: swap link source and target",
    ),
    Mutant(
        "F3",
        FLOW_WORKSPACE,
        "    const double teleportationFlow = alpha + beta * danglingRank;\n",
        "    const double teleportationFlow = alpha + danglingRank;\n",
        "directed PageRank: dangling flow teleports without beta",
    ),
    Mutant(
        "F4",
        FLOW_DIRECTED,
        "      const double stepFlow = flowOfLastStep(danglingRank);\n      data.nodeFlow.assign(data.numNodes, 0.0);",
        "      const double stepFlow = 1.0;\n      data.nodeFlow.assign(data.numNodes, 0.0);",
        "unrecorded teleportation: do not renormalize the last step",
    ),
    Mutant(
        "F5",
        FLOW,
        "link.flow *= nodeFlowSteadyState[link.source] / data.sumLinkOutWeight[link.source] / sumNodeFlow;",
        "link.flow *= nodeFlowSteadyState[link.source] / data.sumLinkOutWeight[link.source];",
        "undirdir/outdirdir link flow: drop the normalization",
    ),
    Mutant(
        "F6",
        FLOW_OUTPUT,
        "node.exitFlow = node.teleportFlow * (1.0 - node.teleportWeight);",
        "node.exitFlow = node.teleportFlow;",
        "recorded teleportation: count self-teleportation as exit flow",
    ),
    Mutant(
        "F7",
        FLOW_OUTPUT,
        "if (sourceIndex == targetIndex)",
        "if (false)",
        "leaf enter/exit flow: count a self-link",
    ),
    Mutant(
        "F8",
        FLOW_OUTPUT,
        "node.enterFlow = (sumTeleportFlow - node.teleportFlow) * node.teleportWeight;",
        "node.enterFlow = sumTeleportFlow * node.teleportWeight;",
        "recorded teleportation: count self-teleportation as enter flow",
    ),
    Mutant(
        "F9",
        FLOW_REGULARIZED,
        "config.noSelfLinks ? N - 1 : N;",
        "N;",
        "regularized: a prior without self-links that counts them",
    ),
    Mutant(
        "F10",
        FLOW_REGULARIZED,
        "(static_cast<double>(Np) * Np * Np);",
        "(static_cast<double>(Np) * Np);",
        "regularized state network: the prior of too dense a network",
    ),
    Mutant(
        "F11",
        FLOW_REGULARIZED,
        "priorRate(network, config) / averageWeight, links.out.means()",
        "priorRate(network, config), links.out.means()",
        "regularized directed: a prior that depends on the unit of the weights",
    ),
    Mutant(
        "F12",
        FLOW_REGULARIZED_MULTILAYER,
        "(static_cast<double>(m_nodes.numLayersOfNode[i]) * m_nodes.numPhysicalNodes);",
        "m_nodes.numPhysicalNodes;",
        "regularized multilayer: the prior within a layer is not shared by the layers",
    ),
    Mutant(
        "F13",
        LAYERS,
        "    if (targetLayer != layer.id)\n      addLink(",
        "    addLink(",
        "regularized multilayer: a prior between layers that links to the own layer",
    ),
    Mutant(
        "F14",
        LAYERS,
        "scale += (1.0 - relaxRate) / layer.links->outWeight(node);",
        "scale += 1.0 / layer.links->outWeight(node);",
        "multilayer: relax less often than at the relax rate",
    ),
    Mutant(
        "F15",
        LAYERS,
        "weight * outLinks.weight(e) / sumOutWeight);",
        "weight * outLinks.weight(e));",
        "links between layers: weigh them by the links that the walk goes on along",
    ),
    Mutant(
        "F16",
        NETWORK_FLOW,
        "return flow * (linksTakeSmallerMarkovTime ? std::min(markovTime, markovTimes[target]) : markovTime);",
        "return flow * markovTime;",
        "variable Markov time: scale a link without direction by one of its ends",
    ),
    Mutant(
        "F17",
        FLOW_REGULARIZED_MEMORY,
        "std::log(N) / (N * N);",
        "std::log(N) / (N * N * N);",
        "regularized memory network: the prior of too sparse a network",
    ),
    Mutant(
        "F18",
        FLOW_REGULARIZED_MEMORY,
        "m_memories[i].weight *= m_landing[pair.target] / sumWeight;",
        "m_memories[i].weight = m_landing[pair.target] / m_numStates[pair.target];",
        "regularized memory network: a prior that does not follow the weight from the remembered node",
    ),
    Mutant(
        "F19",
        FLOW_REGULARIZED_MEMORY,
        "m_weightFromItself[s] = weightWithoutMemory(s);",
        "m_weightFromItself[s] = 0.0;",
        "regularized memory network: a prior self-link where no state remembers its own node",
    ),
    # What the searches within modules and for modules of modules minimize. S1 to S3 have been in
    # Infomap (#1789, #1790 and #1791), and so have faults like S4, S5 and S9, which the search
    # oracle found.
    Mutant(
        "S1",
        OPTIMIZER,
        "  objectiveConfig.recordedTeleportation = config.recordedTeleportation;\n",
        "",
        "super modules: leave out the recorded teleportation",
    ),
    Mutant(
        "S2",
        SEARCH,
        "new PartitionSearch(*this, std::move(config), m_nodesAreModules)",
        "new PartitionSearch(*this, std::move(config), false)",
        "search within a module of modules: take the modules for leaf nodes",
    ),
    Mutant(
        "S3",
        OPTIMIZER,
        "  if (config.isRegularizedMultilayerFlow())\n    return",
        "  if (false)\n    return",
        "super modules: teleportation within layers as over the whole network",
    ),
    Mutant(
        "S4",
        ENTROPY,
        "static_cast<double>(numModules) + (m_networkCanBeLeft ? 1.0 : 0.0);",
        "static_cast<double>(numModules);",
        "entropy correction within a module: no exit codeword in the index codebook",
    ),
    Mutant(
        "S5",
        LEAF_NODES,
        "      clone.ensurePhysicalNodes() = node.physicalNodes();\n",
        "",
        "search within a module of hard modules: lose their physical nodes",
    ),
    Mutant(
        "S9",
        MEM,
        "    if (node.physicalNodes().empty())\n      flowByPhysicalId",
        "    flowByPhysicalId",
        "one module of hard modules: count them as states of one physical node",
    ),
    Mutant(
        "S6",
        BASE_H,
        "    exitNetworkFlow = root.data.exitFlow;\n",
        "    exitNetworkFlow = 0.0;\n",
        "search within a module: no exit codeword in the index codebook",
    ),
    Mutant(
        "S7",
        SEARCH,
        "  parameters.preferredNumModules = search->m_config.preferredNumberOfModules;\n",
        "",
        "search within a module: the preferred number of modules counts there too",
    ),
    Mutant(
        "S8",
        SEARCH,
        "  m_tree.objective().setNumNodes(m_tree.numLeafNodes());\n",
        "",
        "entropy correction within a module: the nodes of the whole network",
    ),
    Mutant(
        "S10",
        OPTIMIZER,
        "  if (config.isRegularizedMemoryFlow())\n    return",
        "  if (false)\n    return",
        "super modules: no teleportation by what the states remember",
    ),
    Mutant(
        "S11",
        REGULARIZED_MEM,
        "    flow.enter -= within.enter;\n",
        "",
        "regularized memory network: a node that leaves its module teleports to itself",
    ),
]


def build_env(invariants: bool) -> dict[str, str]:
    env = dict(os.environ)
    if shutil.which("ccache"):
        env.setdefault(
            "CC", "ccache clang" if sys.platform == "darwin" else "ccache gcc"
        )
        env.setdefault(
            "CXX", "ccache clang++" if sys.platform == "darwin" else "ccache g++"
        )
    env["OPENMP"] = "0"
    if invariants:
        flags = env.get("CXXFLAGS", "") + " -DINFOMAP_CHECK_INVARIANTS=1"
        env["CXXFLAGS"] = flags.strip()
    env.setdefault("INFOMAP_BUILD_JOBS", "4")
    return env


def build(invariants: bool = True) -> bool:
    proc = subprocess.run(
        [sys.executable, "setup.py", "build_ext", "--inplace", "--force"],
        cwd=REPO,
        env=build_env(invariants),
        capture_output=True,
        text=True,
        check=False,
    )
    return proc.returncode == 0


CPP_BUILD = REPO / "build" / "mutation"
CPP_TARGETS = ["infomap_cpp_flow_oracle_tests", "infomap_cpp_search_oracle_tests"]


def build_cpp() -> bool:
    configure = ["cmake", "-S", str(REPO), "-B", str(CPP_BUILD)]
    if shutil.which("ninja"):
        configure += ["-G", "Ninja"]
    configure += ["-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON"]
    configure += ["-DINFOMAP_CHECK_INVARIANTS=ON"]
    configure += ["-DINFOMAP_FEATURES=lossy-map-equation regularized-multilayer"]
    make = ["cmake", "--build", str(CPP_BUILD), "--target", *CPP_TARGETS]
    make += ["--parallel", str(os.cpu_count() or 1)]
    return all(
        subprocess.run(cmd, cwd=REPO, capture_output=True, check=False).returncode == 0
        for cmd in (configure, make)
    )


def run_cpp_tests(timeout: int) -> tuple[str, list[str]]:
    """As run_tests(), with the failing test cases of the C++ oracles."""
    failed = set()
    for target in CPP_TARGETS:
        try:
            proc = subprocess.run(
                [str(CPP_BUILD / target)],
                cwd=REPO,
                capture_output=True,
                text=True,
                timeout=timeout,
                check=False,
            )
        except subprocess.TimeoutExpired:
            return "timeout", sorted(failed)
        if proc.returncode == 0:
            continue
        case = ""
        failed_before = len(failed)
        for line in proc.stdout.splitlines():
            if line.startswith("TEST CASE:"):
                case = line.split(":", 1)[-1].split(" [")[0].strip()
            elif "ERROR:" in line:
                failed.add(case)
        if len(failed) == failed_before:
            return f"crash ({proc.returncode})", sorted(failed)
    return ("fail", sorted(failed)) if failed else ("pass", [])


def run_suites(suites: list[str], args: argparse.Namespace) -> tuple[str, str]:
    """The result of the first suite that kills the mutant, and what each says of it."""
    results = []
    for suite in suites:
        if suite == "cpp":
            built = build_cpp()
        else:
            built = build(not args.no_invariants)
        if not built:
            return "build", ""
        if suite == "cpp":
            status, failed = run_cpp_tests(args.timeout)
            by = "; ".join(failed)
        else:
            status, failed = run_tests(args.slow, args.timeout)
            by = summarize(failed)
        results.append((status, by))
    killed = [status for status, _ in results if status != "pass"]
    return killed[0] if killed else "pass", "; ".join(by for _, by in results if by)


def run_tests(slow: bool, timeout: int) -> tuple[str, list[str]]:
    """'pass', 'fail', 'invariant', 'crash' or 'timeout', and the failing test ids."""
    env = dict(os.environ)
    env["PYTHONPATH"] = str(REPO / "interfaces" / "python" / "src")
    # test_metamorphic.py runs Infomap at import time, so a fault can fail its
    # collection; without the flag that would stop the whole session.
    cmd = [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", "-rfE"]
    cmd += ["--continue-on-collection-errors"]
    cmd += ORACLE_TESTS + (["--run-slow"] if slow else ["-m", "not slow"])
    try:
        proc = subprocess.run(
            cmd,
            cwd=REPO,
            env=env,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return "timeout", []
    if proc.returncode == 0:
        return "pass", []
    failed = [
        line.split()[1]
        for line in proc.stdout.splitlines()
        if line.startswith(("FAILED ", "ERROR "))
    ]
    if not failed:
        # No test summary: pytest itself died, e.g. on an abort in the engine.
        return f"crash ({proc.returncode})", []
    kind = "invariant" if any(m in proc.stdout for m in INVARIANT_MARKS) else "fail"
    return kind, failed


def summarize(failed: list[str]) -> str:
    files: dict[str, int] = {}
    for test in failed:
        name = Path(test.split("::")[0]).stem.removeprefix("test_")
        files[name] = files.get(name, 0) + 1
    return ", ".join(f"{name} {n}" for name, n in sorted(files.items()))


def _interrupt(signum, frame):
    raise KeyboardInterrupt


def main() -> int:
    signal.signal(signal.SIGTERM, _interrupt)
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("keys", nargs="*", help="mutants to run (default: all)")
    parser.add_argument(
        "--suite",
        choices=("python", "cpp"),
        help="run only this one (default: both)",
    )
    parser.add_argument("--slow", action="store_true", help="include the slow tests")
    parser.add_argument(
        "--no-invariants",
        action="store_true",
        help="build without the invariant checks, like the release wheels",
    )
    parser.add_argument("--timeout", type=int, default=1800)
    args = parser.parse_args()
    chosen = [m for m in MUTANTS if not args.keys or m.key in args.keys]

    suites = [args.suite] if args.suite else ["cpp", "python"]
    # A suite that fails without a fault kills every mutant
    status, by = run_suites(suites, args)
    if status != "pass":
        print(f"The unchanged source gives: {status} {by}", file=sys.stderr)
        return 1
    rows = []
    for mutant in chosen:
        path = REPO / mutant.path
        original = path.read_text()
        count = original.count(mutant.old)
        if count == 0:
            rows.append((mutant, "stale", ""))
            continue
        try:
            path.write_text(original.replace(mutant.old, mutant.new))
            status, by = run_suites(suites, args)
        finally:
            path.write_text(original)
        rows.append((mutant, status, by))
        print(f"{mutant.key}: {status} {by}", file=sys.stderr, flush=True)

    if "python" in suites:
        build(invariants=False)

    print("| Mutant | File | Change | Result | Killed by |")
    print("|---|---|---|---|---|")
    for mutant, status, by in rows:
        result = "survived" if status == "pass" else status
        print(
            f"| {mutant.key} | `{Path(mutant.path).name}` | {mutant.what} | {result} | {by} |"
        )
    survived = sum(status == "pass" for _, status, _ in rows)
    stale = sum(status == "stale" for _, status, _ in rows)
    run = len(rows) - stale
    print(f"\n{run - survived} of {run} killed, {survived} survived, {stale} stale.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
