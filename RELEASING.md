# Releasing

Infomap releases are tag-driven and published by GitHub Actions.
The normal path does not involve publishing to PyPI or npm from a local shell.

Public release deliverables are:

- native CLI release assets
- the `infomap` Python package
- the `infomap` R package:
  - source tarball: `infomap_X.Y.Z.tar.gz`
  - macOS binaries: `infomap_X.Y.Z-rrelease-macos.tgz` and
    `infomap_X.Y.Z-roldrel-macos.tgz`
  - Windows binaries: `infomap_X.Y.Z-rrelease-windows.zip` and
    `infomap_X.Y.Z-roldrel-windows.zip`
- the `@mapequation/infomap` npm package
- multi-arch Docker images published to GHCR for `linux/amd64` and
  `linux/arm64`
- the Python documentation site, built from `interfaces/python/source/`
  and `README.rst` and deployed to GitHub Pages

Internal-supported packages and secondary Docker images are outside the default
public release flow unless a maintainer explicitly widens the release scope.

## One-time repository setup

Configure these integrations before the first release:

1. Create the GitHub environments `pypi-release` and `npm-release` (and, for
   the prerelease workflow, `pypi-prerelease` and `npm-prerelease`).
2. Add the required reviewers to these environments.
3. Configure PyPI trusted publishing for project `infomap` with owner
   `mapequation`, repository `infomap`, workflow `release.yml`, and
   environment `pypi-release`.
4. Configure npm trusted publishing for package `@mapequation/infomap` with
   owner `mapequation`, repository `infomap`, workflow `release.yml`, and
   environment `npm-release`.
5. Remove the legacy registry secrets after you confirm that trusted
   publishing works:
   - `PYPI_USERNAME`
   - `PYPI_PASSWORD`
   - `NPM_TOKEN`
6. Keep `release-please-config.json` aligned with the historic tag format:
   `include-v-in-tag: true` and `include-component-in-tag: false`.
   Infomap's existing releases use tags like `v2.9.2`, not
   `infomap-v2.9.2`. If you let Release Please add the component prefix,
   the first release PR after the migration can re-include already
   released commits and generate an overlapping `CHANGELOG.md`.
7. Confirm that the repository has these secrets for the Release Please
   GitHub App:
   - `RELEASE_PLEASE_APP_ID`
   - `RELEASE_PLEASE_PRIVATE_KEY`

   The app needs repository permissions for contents, pull requests, and
   issues. Do not use the default `GITHUB_TOKEN` for Release Please: tags
   created with `GITHUB_TOKEN` do not trigger the follow-up `release.yml`
   workflow that publishes packages.
8. Confirm that GitHub Actions can publish this repository's package to GHCR.
   The release workflow uses `GITHUB_TOKEN` with `packages: write` permission
   and publishes `ghcr.io/mapequation/infomap`.
9. Add repository dispatch tokens for the downstream update workflows fired at
   the end of `release.yml` (all send `event_type=infomap_release_published`):
   - `HOMEBREW_INFOMAP_REPO_DISPATCH_TOKEN` → `mapequation/homebrew-infomap`
   - `PYTHON_DOCS_DISPATCH_TOKEN` → `mapequation/infomap-python-docs`
   - `MAPEQUATION_REPO_DISPATCH_TOKEN` → `mapequation/mapequation.github.io`

## Normal release flow

1. Merge ordinary pull requests to `master` using Conventional Commit messages.
2. Let `.github/workflows/release-please.yml` open or update the release PR.
3. Review the release PR. Verify the main release version fields moved to the
   same `X.Y.Z` and match the PR title:
   - `package.json` (`version`) — drives the npm package
   - `src/version.h` (`INFOMAP_VERSION`) — compiled into the native CLI
   - `interfaces/python/src/infomap/_version.py` (`__version__`) — Python package
   - `interfaces/R/infomap/DESCRIPTION` (`Version`) — R package version only
   - `CITATION.cff` (`version`) — citation metadata

   Also confirm `CHANGELOG.md` contains only entries new since the last
   `vX.Y.Z` tag. If a version field did not move, the issue is in
   `release-please-config.json` `extra-files`, not in the PR.

   If `result-changes/` has files, merge a small `docs:` PR before you merge
   the release PR. In it, compare the codelengths with the last release over
   some networks and seeds, put the numbers in `result-changes/search.csv`,
   merge rows about the same symptom, and run
   `python3 scripts/release_result_changes.py X.Y.Z`. The script moves the rows
   into `RESULT_CHANGES.csv` as `X.Y.Z` and deletes the files. Release Please
   does not edit either.

   The R package is not a separate Release Please component. Release Please
   bumps its committed `DESCRIPTION` version as a generic `extra-files` entry so
   release artifacts and repository metadata stay aligned.
   `scripts/stage_r_package.py` also resyncs the staged `DESCRIPTION` from
   `_version.py` whenever `make build-r` or the r-universe `configure` script
   runs.

   Before you merge, run `make bench-correctness` on the release PR's branch.
   It runs a debug build over the benchmark networks and re-scores every
   tree, in about two hours with three jobs. It is not in CI because the
   networks are fetched with the private `netgamut` package; the
   docstring of `scripts/benchmarks/run_correctness_sweep.py` says how to get
   them.
4. Merge the release PR.
5. Release Please creates the `vX.Y.Z` tag and the GitHub Release.
   Add a link to the result changes page
   (`https://mapequation.org/infomap-python-docs/result-changes.html`) to the release
   notes when the release has rows in `RESULT_CHANGES.csv`.
6. `.github/workflows/release.yml` runs for that tag and:
   - waits for the CI run on the release commit to have passed
     (`verify-master-ci`) before it publishes anything. That commit's push to
     `master` already ran the full Python and R test matrices. The release
     workflow does not re-run them; it only builds the release artifacts. The
     workflow tolerates a master run that is red purely from GitHub
     setup-phase infra flakes (the same class `ci-auto-rerun.yml` retries); a
     real job failure blocks the release.
   - builds the native release assets (and runs the C++ test suite)
   - builds the Python sdist and wheels (cibuildwheel imports and smoke-tests
     each wheel as it builds)
   - builds the R source tarball once, then builds macOS and Windows R
     binaries from that exact tarball for both R `release` and `oldrel`
   - builds and verifies the npm package
   - attaches assets to the GitHub Release
   - builds, smoke-tests, and publishes multi-arch Docker images to GHCR:
     - `ghcr.io/mapequation/infomap:X.Y.Z`
     - `ghcr.io/mapequation/infomap:latest`
     - `ghcr.io/mapequation/infomap:notebook-X.Y.Z`
     - `ghcr.io/mapequation/infomap:notebook`
   - publishes to PyPI behind `pypi-release` (with PEP 740 attestations)
   - publishes to npm behind `npm-release` (with `--provenance`)
   - dispatches the downstream update workflows: the Homebrew tap
     (`homebrew-infomap`), the Python documentation site
     (`infomap-python-docs`), and the mapequation.org website
     (`mapequation.github.io`)

   The R package is also continuously published by r-universe from
   `master`; the release workflow does not push to r-universe directly.

   `workflow_dispatch` for `.github/workflows/release.yml` rebuilds and
   republishes an existing tag. Use it only after you confirm that the target
   version does not already exist on a registry that rejects duplicate
   uploads.

## Feature prerelease wheels

Feature prerelease wheels use the same `infomap` package name and Python
prerelease versions. They are wheel-only artifacts because sdists are rebuilt
by installers and cannot reliably preserve compile-time feature flags.

`.github/workflows/prerelease.yml` has two modes:

- Tag pushes for `vX.Y.Z-rc.N` or `vX.Y.Z-beta.N` build the full Python and
  JavaScript prerelease and publish to PyPI and npm.
- Manual `workflow_dispatch` runs build feature-enabled Python wheels only.
  Use `publish=false` first to build artifacts for inspection.

When you publish feature wheels, use a prerelease version that is not already
on PyPI:

```bash
python -m pip install --pre infomap
python -m pip install "infomap==X.Y.ZrcN"
```

Stable releases remain feature-free unless a feature graduates out of its
compile-time gate.

## R Package Publishing

GitHub Releases ship the R source tarball plus macOS and Windows binaries.
Linux users install the source tarball or use r-universe. The release workflow
does not attach Linux R binaries. Unlike the conventional macOS and Windows
binary channels, `R CMD INSTALL --build` produces Linux artifacts tied to the
runner's specific R and glibc environment.

The R release filenames are intentionally unique across R versions:

| Asset | Filename |
| ----- | -------- |
| Source | `infomap_X.Y.Z.tar.gz` |
| macOS, R release | `infomap_X.Y.Z-rrelease-macos.tgz` |
| macOS, R oldrel | `infomap_X.Y.Z-roldrel-macos.tgz` |
| Windows, R release | `infomap_X.Y.Z-rrelease-windows.zip` |
| Windows, R oldrel | `infomap_X.Y.Z-roldrel-windows.zip` |

r-universe is continuous off `master` and usually publishes within minutes of
a merged commit. It is separate from the tag-driven GitHub Release flow:

- Registry source of truth:
  `https://github.com/mapequation/mapequation.r-universe.dev`
- User-facing package endpoint:
  `https://mapequation.r-universe.dev`
- Auto-managed build repository and run history:
  `https://github.com/r-universe/mapequation/actions/workflows/build.yml`
- Reusable deploy workflow maintained by r-universe:
  `https://github.com/r-universe-org/workflows`

The registry repository's `packages.json` declares `subdir` for this package.
If you move or rename the R package directory, update `subdir` there. Do not
edit `https://github.com/r-universe/mapequation` directly; r-universe generates
it from the registry.

### Conventional Commit to version bump

Release Please derives the bump from commit messages on `master` since the
last `vX.Y.Z` tag:

| Commit prefix                       | Bump  |
| ----------------------------------- | ----- |
| `fix:`                              | patch |
| `feat:`                             | minor |
| `feat!:` / `BREAKING CHANGE:` body  | major |
| `chore:`, `docs:`, `test:`, `ci:`   | none  |

If the proposed bump does not match the commit log
(`git log vLAST..master --oneline`), investigate before you merge.

### Python API deprecation policy

A deprecated method, property, class, or keyword carries a
`.. deprecated:: <version>` note in its docstring, keeps working, and returns
the same values as its non-deprecated replacement. How loudly it warns at
runtime depends on how the caller reaches it — three tiers, all pinned by
`test/python/test_deprecations.py` (plus `test/python/test_wrapper_args.py`
for the parameters):

The two runtime classes are named once each, as `LEGACY_SURFACE_WARNING` and
`TYPED_PARAMETER_WARNING` in `interfaces/python/src/infomap/_options.py` (generated
from `scripts/generate_binding_options.py`). Change them there, not at the call
sites, and keep them ordered by volume.

Each is a dedicated subclass (`LegacySurfaceWarning(DeprecationWarning)`,
`TypedParameterWarning(FutureWarning)`), not the built-in class itself. Filters
match by class hierarchy, so every `-W` spelling on the base class still catches
them; naming the tier silences that tier alone. That is what the suite does —
`ignore::infomap._options.LEGACY_SURFACE_WARNING` where a test exercises the
legacy surface on purpose, rather than `ignore::DeprecationWarning`, which would
also hide the warnings a test is there to catch.

- **`LEGACY_SURFACE_WARNING`, a `DeprecationWarning`** — the legacy stateful
  surface: the `Result` accessors mirrored on `Infomap` (`get_modules`,
  `codelength`, …), the advanced-tier keywords on `Infomap()` / `Infomap.run`,
  `from_options` / `run_with_options` / `from_scipy_sparse_matrix` /
  `from_edge_index`, the `depth` / `depth_level` spellings of the `level`
  selector on the `Result` readers and `write_clu` together with the
  `Result.max_depth` alias of `num_levels` (#789, 2.16), the
  `annotate_networkx_graph` / `annotate_igraph_graph` spellings of
  `annotate_networkx` / `annotate_igraph` (#791, 2.16), the `node_id` /
  `layer_id` / `node_ids` spellings of `node_id_attribute` /
  `layer_id_attribute` / `node_labels` on the graph constructors and finders
  (#791 §2, 2.16), and the
  `Options` fields the parameter policy classifies
  `remove` for Python (`threads`, `silent`, `verbosity_level`,
  `print_config_fingerprint`) when one is set on `Options` itself — those leave
  `Options` too, so the object the migration points at has to say so. Shown in
  `__main__` under PEP 565, so `python analysis.py` sees it while a library that
  merely imports Infomap does not. This tier was `PendingDeprecationWarning`
  until #915: CPython's default filters ignore that class outright, so the
  removal window reached nobody and the exit criterion it was supposed to
  satisfy was self-certifying.

  The removed-field warning fires from `Options.__post_init__`, so every place
  the package builds an `Options` on its own behalf (merging keyword overrides,
  the run-context base, the rendered-args funnel, folding in an inferred flow
  model) runs under `_internal_construction()` from `_options.py`. A new
  internal funnel that constructs an `Options` from values the caller already
  supplied must do the same, or the caller hears about one field once per
  plumbing step and `test_no_self_warnings_on_import_construct_run_repr_summary`
  fails. A caller's mapping or bare keywords are *not* internal: converting
  them is where their removed fields get announced.
- **Docs-only, no runtime warning** — the `add_*` build-from-graph adapters
  (`add_networkx_graph`, `add_scipy_sparse_matrix`, `add_edge_index`,
  `add_igraph_graph`). The `.. deprecated::` note is the only signal.
- **`TYPED_PARAMETER_WARNING`, a `FutureWarning`** — an explicitly passed
  deprecated *parameter* (`include_self_links`, `pretty`): silently ignoring or
  rewriting an argument the caller actually typed hides a migration they need to
  make. Shown under every filter, which is where scikit-learn, pandas and NumPy
  each landed for a scientific audience. It moved up with the tier below it, so
  the two stay distinct rather than collapsing into one class.

The R package follows the same policy from the same data: `construct_args()`
announces an `infomap_options()` field the policy classifies `remove` for R
(`threads`, `print_config_fingerprint`) with `.Deprecated()` when it is set
away from its default, and `?infomap_options` carries the note for both
`remove` and `deprecate` fields — all generated by
`scripts/generate_binding_options.py` from `overrides.json`, so a policy change
regenerates the R stamps along with the Python ones. `deprecate`-classified R
fields (`silent`, `verbosity_level`) get the documentation note only until the
R option-surface decision (#757) settles their fate.

On the command line, a flag that is a no-op pending removal (`--pretty`) warns
once when typed, after logging is initialised so `--silent` mutes it.

**Removal is a major-version event** (`feat!:` / `BREAKING CHANGE`), never part
of a minor or patch release.

Always include the version in the directive (`.. deprecated:: 2.15`) — Sphinx
renders an empty version otherwise. Use the release in which the deprecation
first shipped; the 2.x → 3.0 wave deprecating the pre-redesign API is `2.15`
(2.14.0 shipped the redesign but no versioned markers or runtime warnings).

### Python version support policy

The supported Python versions follow
[SPEC 0](https://scientific-python.org/specs/spec-0000/) one release behind:
Python 3.N is dropped on the date SPEC 0 drops 3.N+1 (#813). Infomap has no
runtime dependencies, so nothing upstream forces a faster pace. 3.11 is still
the largest single cohort in the PyPI download data, so the calendar alone
would strand the most users.

| Python | SPEC 0 drops it | Infomap drops it                        |
| ------ | --------------- | --------------------------------------- |
| 3.11   | 2025-10-23      | due 2026-10-01; first release after 3.0 |
| 3.12   | 2026-10-01      | 2027-10-07                              |
| 3.13   | 2027-10-07      | 2028-10-06                              |

The date is when a bump becomes due, not a release trigger: the bump ships in
the next release after it. It never ships in a major that also removes API
surface, so one upgrade does not carry two unrelated breaks. That is why 3.0
ships on `>=3.11` even though 3.11 is due earlier. A floor bump does not need
a major version, because pip keeps an older interpreter on the last release
that supports it.

Bump everything in one PR:

- `requires-python` and the `Programming Language :: Python :: 3.N`
  classifiers in `pyproject.toml` (ruff's pyupgrade target follows
  `requires-python`)
- pyright `pythonVersion` in `pyproject.toml`
- the `python-version` test matrix and `CIBW_BUILD` in
  `.github/workflows/_python-package.yml`
- the baseline tools line in `AGENTS.md`

Each floor unlocks cleanups in `interfaces/python/src/infomap/`. Do them in the
bump PR or in a follow-up:

- **`>=3.12`:** replace the `_external_stacklevel()` frame walker in
  `_options.py` with `warnings.warn(..., skip_file_prefixes=...)`.
- **`>=3.13`:** use `warnings.deprecated` (PEP 702) for the method
  deprecations instead of hand-rolled `DeprecationWarning`s, which also gives
  pyright and IDEs a strike-through.
- **`>=3.14`:** the interpreter's own "did you mean" for keyword arguments
  makes the `_OptionsMeta` suggestion shim in `_options.py` nearly redundant.
  Keep the richer variant in `_run.py`, which also points at the parameter
  reference.

### Red flags that block merge

- **Tag format regressed.** PR title shows `infomap-vX.Y.Z` instead of
  `vX.Y.Z`. Means `include-component-in-tag` flipped to `true`. Fix
  `release-please-config.json` first; do not merge the release PR.
- **CHANGELOG contains duplicate entries.** Entries near the top are
  already present further down. Release Please rebuilt from the wrong
  base tag. Close the stale release PR (or delete the
  `release-please--branches--...` branch) and rerun
  `.github/workflows/release-please.yml` so it rebuilds from the latest
  existing `vX.Y.Z` tag.
- **Version surfaces out of sync.** One of the four `extra-files` did
  not move. Fix `release-please-config.json` and rerun release-please;
  do not patch the PR by hand.
- **Bump does not match commits.** E.g. only `fix:` commits but a minor
  bump appears. Inspect the log; a stray `feat:` can be hiding, or the
  config has changelog-section overrides that need attention.

## Documentation publishing

`release.yml` does not deploy documentation itself. After a tagged release it
dispatches the `mapequation/infomap-python-docs` repository (via the
`notify-python-docs` job, `event_type=infomap_release_published`). That
downstream repository builds and deploys the published Python docs site. The
parallel `notify-mapequation` dispatch refreshes the
`mapequation/mapequation.github.io` website.

On pull requests, the `docs` job in `.github/workflows/ci.yml` runs
`make build-docs` to verify the site still builds. CI deploys nothing.
The `docs/` directory is build output and is not tracked in the repo.
This repository has no GitHub Pages site: `mapequation.org/infomap/` is
served by `mapequation/mapequation.github.io`, and enabling Pages here would
take that path over.

## Recovery

Before any recovery action, verify what actually published. Registry
state is the source of truth, not the workflow log:

```bash
gh release view vX.Y.Z
pip index versions infomap
npm view @mapequation/infomap versions --json
docker buildx imagetools inspect ghcr.io/mapequation/infomap:X.Y.Z
docker buildx imagetools inspect ghcr.io/mapequation/infomap:notebook-X.Y.Z
```

If a recovery action would conflict with what is already published, stop
and resume from the failed job instead. Never delete or rewrite a tag
whose version exists on PyPI or npm.

After the first release carrying them, confirm the signed attestations were
emitted (generated by the `attestations: true` PyPI publish and the
`npm publish --provenance` step):

```bash
# PyPI (PEP 740, sigstore-backed): the release files carry a provenance URL.
# Check the "Provenance" panel on https://pypi.org/project/infomap/#files,
# or via the JSON API:
curl -s https://pypi.org/pypi/infomap/json | \
  python3 -c 'import sys,json; [print(u["filename"], bool(u.get("provenance"))) for u in json.load(sys.stdin)["urls"]]'

# npm provenance: shown on the npmjs.org version page, or:
npm view @mapequation/infomap --json | python3 -c 'import sys,json; print("provenance" in json.load(sys.stdin).get("dist",{}))'
```

If a release only partially succeeds:

- If GitHub Release assets fail, rerun `.github/workflows/release.yml` with
  `workflow_dispatch` for the same tag to rebuild and re-attach the GitHub
  Release assets before you approve registry publishing.
- If PyPI fails before any successful publish, fix the configuration problem and
  rerun `.github/workflows/release.yml` with `workflow_dispatch` for the same
  tag, or rerun `publish-pypi` in the original workflow if its artifacts are
  still available.
- If npm fails before any successful publish, fix the configuration problem and
  rerun `.github/workflows/release.yml` with `workflow_dispatch` for the same
  tag, or rerun `publish-npm` in the original workflow if its artifacts are
  still available.
- If GHCR publishing fails before any successful publish, fix the configuration
  problem and rerun `.github/workflows/release.yml` with `workflow_dispatch`
  for the same tag. If the workflow already published any GHCR tags, inspect
  the registry state before you rerun it, because the workflow also updates
  the mutable `latest` and `notebook` tags.
- If a registry publish already succeeded, do not delete or rewrite the tag.
  Resume from the remaining failed job and keep the published version.

Reserve manual publish from a local shell for incident recovery only.
The fallback commands remain in the `Makefile`, but they now build directly from
the repository root rather than from a staged `build/py` package tree. Treat
any local publish as an exception and document it in the release notes or issue
tracker.
