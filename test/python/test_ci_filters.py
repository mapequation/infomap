"""The CI path filters must cover the files whose gates they trigger.

`.github/filters.yml` decides which lanes run on a pull request, and
`ci-summary` treats a skipped lane as success. A gate whose inputs match no
pattern in its own lane's filter therefore does not merely run less often --
it never runs, and the required check goes green with nothing verified.

Two gates depend on that, which is what these tests pin:

- the Python SWIG freshness gate (`_python-package.yml`, keyed off the
  `python-swig` filter) regenerates the wrapper from `interfaces/swig`, and the
  files there may not read a header the filter does not name;
- the binding-option freshness gate (`make test-binding-options-freshness`,
  invoked only from `_js-package.yml`, keyed off the `javascript` filter) owns
  generated artifacts under `interfaces/python` and `interfaces/R`. The list is
  derived from the generator, so a new artifact fails this test instead of
  silently widening the hole.
"""

from __future__ import annotations

import re
from pathlib import Path

import pytest
import yaml

pytestmark = pytest.mark.fast

REPO_ROOT = Path(__file__).resolve().parents[2]
FILTERS = REPO_ROOT / ".github" / "filters.yml"
SWIG_INTERFACE_DIR = REPO_ROOT / "interfaces" / "swig"
GENERATOR = REPO_ROOT / "scripts" / "generate_binding_options.py"


def _flatten(value):
    """filters.yml uses YAML anchors, so a filter is a list of str and lists."""
    for item in value:
        if isinstance(item, list):
            yield from _flatten(item)
        else:
            yield item


def _pattern_to_regex(pattern: str) -> re.Pattern[str]:
    """Translate the glob subset dorny/paths-filter uses into a regex.

    Handles `**` (crossing separators) and `*` (within one segment), which is
    everything filters.yml actually uses.
    """
    out: list[str] = []
    index = 0
    while index < len(pattern):
        if pattern.startswith("**/", index):
            out.append("(?:.*/)?")
            index += 3
        elif pattern.startswith("**", index):
            out.append(".*")
            index += 2
        elif pattern[index] == "*":
            out.append("[^/]*")
            index += 1
        else:
            out.append(re.escape(pattern[index]))
            index += 1
    return re.compile(f"^{''.join(out)}$")


@pytest.fixture(scope="module")
def filters() -> dict[str, list[str]]:
    if not FILTERS.is_file():
        pytest.skip("filters.yml not available in this layout")
    loaded = yaml.safe_load(FILTERS.read_text())
    return {
        name: list(_flatten(value))
        for name, value in loaded.items()
        if isinstance(value, list) and not name.startswith("_")
    }


def _uncovered(paths: list[str], patterns: list[str]) -> list[str]:
    compiled = [_pattern_to_regex(p) for p in patterns]
    return [path for path in paths if not any(r.match(path) for r in compiled)]


def _binding_option_artifacts() -> list[str]:
    """The tracked outputs of scripts/generate_binding_options.py.

    Read from the generator's own module-level path constants so a new output
    shows up here without anyone remembering to add it.
    """
    if not GENERATOR.is_file():
        pytest.skip("generator not available in this layout")
    text = GENERATOR.read_text()
    found = re.findall(r'^[A-Z_]+_OUT\s*=\s*Path\("([^"]+)"\)', text, re.MULTILINE)
    assert found, "no *_OUT = Path(...) constants found; the generator changed shape"
    return sorted(set(found))


def test_swig_reads_no_header_of_the_engine():
    """Interface files declare what the bindings expose, and include no src/ header.

    A header that SWIG reads puts every public function in it into the bindings.
    It would also have to fire `python-swig`: ci.yml derives `run-swig-freshness`
    from that filter, which names the interface files and no header.
    """
    if not SWIG_INTERFACE_DIR.is_dir():
        pytest.skip("SWIG interface files not available in this layout")
    include = re.compile(r'^\s*%(?:include|import)\s+"(src/[^"]+)"', re.MULTILINE)
    read = {
        path.name: include.findall(path.read_text())
        for path in sorted(SWIG_INTERFACE_DIR.glob("*.i"))
    }
    assert "Infomap.i" in read
    assert not any(read.values()), (
        f"declare these in the interface file instead: {read}"
    )


def test_every_swig_interface_file_is_included_from_infomap_i():
    """Each interface file must be part of the bindings SWIG generates.

    The generators run SWIG on Infomap.i only, so a file that it never reaches
    wraps nothing.
    """
    if not SWIG_INTERFACE_DIR.is_dir():
        pytest.skip("SWIG interface files not available in this layout")
    include = re.compile(r'^\s*%include\s+"([^"/]+\.i)"', re.MULTILINE)
    local = {path.name for path in SWIG_INTERFACE_DIR.glob("*.i")}
    reached = {"Infomap.i"}
    pending = ["Infomap.i"]
    while pending:
        text = (SWIG_INTERFACE_DIR / pending.pop()).read_text()
        for name in include.findall(text):
            if name in local and name not in reached:
                reached.add(name)
                pending.append(name)
    unreached = sorted(local - reached)
    assert not unreached, (
        f"these SWIG interface files are not included from Infomap.i: {unreached}"
    )


def test_binding_option_artifacts_trigger_the_lane_that_checks_them(filters):
    """Every generated binding-option artifact must fire the `javascript` lane.

    That lane is the only place `make test-binding-options-freshness` runs. An
    artifact that does not match it can be hand-edited and merged with the gate
    that owns it skipped.
    """
    artifacts = _binding_option_artifacts()
    uncovered = _uncovered(artifacts, filters["javascript"])
    assert not uncovered, (
        "these artifacts are checked by make test-binding-options-freshness, which "
        "only runs in the javascript lane, but match no javascript pattern: "
        f"{uncovered}"
    )


def test_roxygen_sources_trigger_the_lane_that_checks_the_man_pages(filters):
    """A roxygen comment change must fire the `r` filter.

    `make test-r-man-freshness` runs only in that lane, and the man pages had
    drifted from their sources with nothing to catch it. A roxygen comment lives in
    an ordinary R source file, so the coverage that matters is that those files and
    the generated man pages both match the filter -- otherwise a PR editing one
    skips the lane and the gate never runs.
    """
    # as_posix(), not str(): the filter patterns and _pattern_to_regex are
    # "/"-separated, and str() on Windows yields backslashes, so this would report
    # every R file as uncovered on a platform where the filter is perfectly fine.
    r_files = sorted(
        path.relative_to(REPO_ROOT).as_posix()
        for path in (REPO_ROOT / "interfaces" / "R" / "infomap").rglob("*")
        if path.suffix in {".R", ".Rd"} and path.is_file()
    )
    if not r_files:
        pytest.skip("R package not available in this layout")
    uncovered = _uncovered(r_files, filters["r"])
    assert not uncovered, (
        "these R sources or man pages match no `r` pattern, so a change to them "
        f"would skip the lane that runs make test-r-man-freshness: {uncovered}"
    )


def test_the_generator_is_itself_covered(filters):
    """The generator and its inputs must fire the lane that runs its gate."""
    inputs = [
        "scripts/generate_binding_options.py",
        "scripts/render_parameter_policy.py",
        "scripts/parameter_catalog.py",
        "interfaces/parameters/overrides.json",
    ]
    assert not _uncovered(inputs, filters["javascript"])


@pytest.mark.parametrize(
    "lane",
    [
        "native",
        "python-core",
        "python-packaging",
        "javascript",
        "r",
        "docs",
        "docker",
        "differential",
    ],
)
def test_the_build_flags_trigger_every_lane_that_compiles_with_them(filters, lane):
    """scripts/build_config.py decides the flags of every build of the core."""
    assert not _uncovered(["scripts/build_config.py"], filters[lane])


@pytest.mark.parametrize("lane", ["native", "python-core"])
def test_a_core_change_triggers_the_lanes_that_test_it(filters, lane):
    assert not _uncovered(["src/version.h", "vendor/fmt/format.h"], filters[lane])


@pytest.mark.parametrize("lane", ["javascript", "r"])
def test_a_vendored_header_triggers_the_lanes_that_compile_it(filters, lane):
    assert not _uncovered(["vendor/fmt/format.h"], filters[lane])


@pytest.mark.parametrize("lane", ["docs", "docker", "notebooks", "javascript", "r"])
def test_a_core_change_leaves_the_slow_lanes_to_the_full_tier(filters, lane):
    """Open pull requests wait for the runners these lanes hold, so a core change
    gets them on master, in the full tier."""
    assert _uncovered(["src/version.h"], filters[lane])


@pytest.mark.parametrize(
    "lane, macro", [("javascript", "__EMSCRIPTEN__"), ("r", "INFOMAP_R")]
)
def test_code_that_only_one_package_compiles_triggers_its_lane(filters, lane, macro):
    """No other lane would compile it in the pull request."""
    files = sorted(
        path.relative_to(REPO_ROOT).as_posix()
        for path in (REPO_ROOT / "src").rglob("*")
        if path.suffix in {".h", ".cpp"}
        and re.search(rf"\b{macro}\b", path.read_text(encoding="utf-8"))
    )
    assert files, f"no file in src/ tests {macro}"
    assert not _uncovered(files, filters[lane])


def test_the_option_catalog_triggers_the_gate_on_what_is_generated_from_it(filters):
    """`make test-binding-options-freshness` runs only in the javascript lane."""
    catalog = "src/config/ParameterCatalog.cpp"
    assert (REPO_ROOT / catalog).is_file()
    assert not _uncovered([catalog], filters["javascript"])


@pytest.mark.parametrize("lane", ["python-swig", "python-core", "r"])
def test_the_shared_swig_script_triggers_the_lanes_that_run_it(filters, lane):
    assert not _uncovered(["scripts/swig_outputs.py"], filters[lane])
