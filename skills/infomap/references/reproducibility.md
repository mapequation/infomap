# Reproducibility and Reporting

Use this reference when the user asks for a method section, provenance checklist, run logging, result interpretation, or publication-ready workflow.

## Minimum run record

Record:

- Infomap version and interface: CLI, Python package, or R package.
- Input source, preprocessing steps, node/link definitions, and whether links are weighted or directed.
- Flow model or directedness choice.
- Non-default options, especially `two_level`, state/multilayer/metadata/bipartite settings, and output options.
- `seed` and `num_trials`.
- Output files or objects used for downstream analysis.
- Number of top modules and codelength for the reported run.

## Recommended defaults

- Set `seed` for repeatability.
- Use more than one trial for serious analyses. Around `num_trials=10` suits most analyses; use `num_trials=20` or more (or `Options(converge=True)`) for results you publish. Adjust these numbers for large or time-sensitive runs.
- Separate smoke checks from research runs: use small inputs or one trial to validate setup, then ask before you launch long runs, sweeps, repeated seeds, or notebook executions.
- Save both machine-readable results and human-readable notes.
- Preserve mappings from internal ids to original node labels.
- Keep state-level and physical-node-level outputs separate for higher-order or multilayer data.

## Runtime planning

Use these numbers as orders of magnitude. They are for one trial on an Apple M1 Max with 8 threads, about 10 links per node, and the version that becomes 2.17. Infomap 2.16 takes 4 to 6 times as long and 2 to 3 times the memory. The Python and R packages run the same engine, but adding links one by one in a loop costs extra.

| Links | Ordinary network | State network | Multilayer network |
| ---: | ---: | ---: | ---: |
| 1M | 0.4 s, 0.1 GB | 1 s, 0.2 GB | 2 s, 0.3 GB |
| 5M | 2.5 s, 0.4 GB | 6 s, 0.9 GB | 16 s, 1.2 GB |
| 10M | 6 s, 0.9 GB | 14 s, 1.8 GB | 35 s, 2.4 GB |

Ten trials take 6 to 8 times as long as one. The notebook *Performance and run planning* (`examples/notebooks/benchmark-performance.ipynb`, also in the published Python docs) has the rest: threads, depth, and how to estimate a run.

For large or repeated runs, prefer these options over a fixed high trial count. In Python, pass them through `Options` or as keywords to `infomap.run()`.

- `--converge` stops when more trials no longer shorten the codelength. The trials run one after another.
- `--parallel-trials` runs the trials at the same time, and needs 3 to 5 times the memory. The engine refuses it together with `--converge`.
- `--num-threads` is found from the cpuset, SLURM, or OpenMP limits by default.
- On a cluster, `--trial-offset` and `--trial-results` split the trials over jobs. Merge them with `python -m infomap.merge` or `merge_trial_results` from `infomap.merge`; see `run-infomap-on-hpc.ipynb`. The engine refuses them together with `--converge`.

Practical gating:

- Run without a question only for tiny examples, known-small smoke checks, and single-trial runs where the user requested execution and the resource context is clear.
- Ask before million-link runs, `num_trials=20` on large or state-heavy networks, or any run that could be intrusive in a notebook, shared server, CI job, or memory-limited environment.
- Ask before parameter sweeps, repeated seeds, full notebooks, Docker/Jupyter startup, multilayer/state networks beyond these sizes, or inputs where size is unknown.

## Method-section checklist

An English method paragraph usually states:

- what the network represents;
- whether links are directed and/or weighted;
- which Infomap interface and version you used;
- the key options, including flow model when relevant;
- `seed` and `num_trials`;
- whether you used a two-level or multilevel solution;
- which output you analyzed: top-level modules, hierarchy paths, state nodes, physical nodes, or exported graph attributes.

## Template method text

Use this as a starting point and adapt it to the actual run:

```text
We detected flow-based communities with Infomap using the map equation framework. The network nodes represented [entities], and links represented [interaction or flow definition]. Links were treated as [directed/undirected] and [weighted/unweighted]. We ran Infomap [version/interface] with seed 123 and 20 trials, keeping the solution with the shortest codelength. We analyzed [top-level modules / the multilevel hierarchy / state-level assignments] and recorded the input data, non-default options, codelength, and module assignments for reproducibility.
```

## Result interpretation

- `codelength` summarizes compression quality for the chosen model and run.
- `num_top_modules` is the number of top-level modules.
- Hierarchical output paths encode nested modules; do not collapse them unless the user wants top-level labels.
- State nodes can allow the same physical node to appear in different modules; report whether assignments are state-level or merged to physical nodes.

## Codelength and one-module results

When Infomap returns one top module, the reported `codelength` is normally equal to `one_level_codelength`. That equality does not diagnose the cause by itself; it says the selected result is the non-modular baseline.

- `one_level_codelength` is the non-modular baseline: one codebook for the whole network flow.
- `codelength` is the total description length of the selected partition.
- For modular results, `codelength = index_codelength + module_codelength`.
- `module_codelength` alone is not the value to compare against `one_level_codelength`; the index codebook also costs bits.

Infomap can collapse to one module when candidate modular partitions do not improve the total codelength over the one-level solution. This usually means that, under the current network representation and flow model, modules do not compress the flow better than a one-level description. It is not automatically an error.

If the user expected multiple modules, check:

- **Input semantics**: weights must mean stronger flow or interaction, not distances or dissimilarities unless you transform them. Check that the weights were read at all: the Python graph adapters read only the edge attribute named `weight` (see *Before you trust a run* in `python.md`).
- **Direction and flow model**: verify directedness, observed-flow assumptions, and the installed flow-model or directedness options.
- **Network construction**: check that ids, delimiters, isolated nodes, duplicate links, self-links, and component structure match the intended graph. For dense or aggregated networks, test whether filtering weak links changes the signal.
- **Search stability**: rerun with a fixed `seed`, then increase `num_trials` or compare several seeds to rule out a poor local optimum.
- **Supplied partition diagnostic**: if the installed interface supports cluster-data input and no-optimization codelength calculation, use it to test whether an expected partition compresses flow better than the one-level baseline. For Python, see *Scoring a partition you already have* in `python.md`.
- **Resolution scale**: for exploratory sensitivity analysis, try lower Markov-time settings to look for smaller-scale modules. This is a modeling choice and needs extra thought before you use it in a reported result.
- **Preferred module count**: if the installed interface supports a preferred module count, it can explore what partitions near a target count look like; this is also a modeling choice, not neutral evidence that the data contain that many modules.
- **Representation**: if the data have layers, sequence memory, metadata, or bipartite structure, model those explicitly; do not flatten away the signal.
- **Expectation check**: if no tested representation improves on the one-level codelength, report the one-module result rather than forcing a partition.

Avoid presenting forced module counts as evidence of community structure. Non-default Markov time and preferred module counts can be useful for sensitivity analysis, but they change the model, and you must report them.
