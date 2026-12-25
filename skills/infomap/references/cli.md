# CLI Workflows

Use this reference when the user wants native Infomap commands, file-based analysis, batch jobs, or wrapper-independent output.

## Authority for current syntax

Do not treat this skill as the CLI manual. Before you give runnable commands, inspect the installed binary:

```bash
INFOMAP_BIN="${INFOMAP_BIN:-infomap}"
command -v "$INFOMAP_BIN" || command -v Infomap
"$INFOMAP_BIN" --version
"$INFOMAP_BIN" --help
"$INFOMAP_BIN" -hh
"$INFOMAP_BIN" --print-json-parameters
```

If `infomap` is not found, try `Infomap`. Installed Python packages often provide `infomap`. Native builds can expose `Infomap`.

Use the published user guide at `https://www.mapequation.org/infomap/` for file formats and examples. Use source checkout files only when the user is actually working inside an Infomap repository.

## Stable command shape

The stable CLI pattern is:

```bash
Infomap network_file out_directory [options]
```

When the binary name is uncertain, write examples with `INFOMAP_BIN` and verify current option names from help before you run them.

## Input files

Unless the file starts with a Pajek heading (`*Vertices`, `*Edges`, …), Infomap reads a **link list**: one link per line as `source target [weight]`, with non-negative integer node ids separated by whitespace. Lines starting with `#` are comments.

A CSV export is not a link list. A header row, comma separators, or node names in place of ids stop the run with `Can't parse link data from line '…'` (exit status 2). Convert first: number the nodes, write whitespace-separated rows, and keep the id-to-name table, or write a Pajek file whose `*Vertices` section carries the names. In Python, `infomap.run(rows)` accepts named endpoints directly from 2.17 (see `references/python.md`).

A link list says nothing about direction: links are undirected unless you pass `--directed` or a `--flow-model`.

## Results a program can read

- `-o json` writes `[out_directory]/[name].json` with the codelength, the flow model, and every node's path, module ids, flow, and name. Prefer it over parsing `.tree` text when a script consumes the result.
- `--silent --summary-json -` prints a one-line JSON run summary (codelength, top modules, levels, per-trial codelengths) on stdout. The partition itself is written to files only; `-` is not accepted as `out_directory`.
- Exit status: 0 success, 1 invalid arguments, 2 input cannot be read or parsed or holds no nodes, 3 output cannot be written, 7 internal error. Branch on it instead of matching error text.
- An interrupted run ends by the signal that interrupted it, except on Windows, where it exits with 130. A shell reports that as 130 for SIGINT (Ctrl-C) and 143 for SIGTERM; a parent that waits for the process itself sees the signal instead, for example a negative `returncode` from Python's `subprocess`.

## Generating commands

- Prefer CLI for existing network files, batch jobs, shell pipelines, native output files, or wrapper-independent reproducibility.
- For validation, use tiny inputs or one trial first. Ask before you launch large files, many trials, multiple seeds, parameter sweeps, notebooks, or runs likely to take more than a few minutes.
- Make research commands record the binary version, exact command, input checksum, non-default options, and output directory.
- Use `--print-json-parameters` when available to log the installed version's actual parameter names and defaults.
- For link lists, state/multilayer input, metadata, bipartite data, and output formats, verify the installed help or published guide before you make format-specific claims.

Portable checksum snippet for run logs:

```bash
if command -v sha256sum >/dev/null 2>&1; then
  sha256sum data/input.tsv
else
  shasum -a 256 data/input.tsv
fi
```

## Output choice prompts

- Ask whether the user needs one module id per node, a hierarchy, state-level output, physical-node output, Network Navigator input, or machine-readable tables.
- Choose native output formats only after you check current help, because option names and writer behavior are version-sensitive.
- When a user cites an old command from a discussion or paper, do not copy it verbatim. Translate it through current `--help`, `-hh`, and `--print-json-parameters`.
