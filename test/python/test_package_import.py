import importlib.machinery
import shutil
import subprocess
import sys
from pathlib import Path

import infomap
import pytest

pytestmark = pytest.mark.fast

# A fresh interpreter without site-packages imports a copy of the pure-Python
# package, so the extension is exactly what the test puts next to it.
CHILD = """
import sys
sys.path.insert(0, sys.argv[1])
import infomap
from infomap.merge import merge_trial_results
print("imported", hasattr(infomap, "run"))
"""


def run_copy(tmp_path, extension_bytes=None):
    package = Path(infomap.__file__).parent
    shutil.copytree(
        package,
        tmp_path / "infomap",
        ignore=shutil.ignore_patterns("_infomap*", "__pycache__"),
    )
    if extension_bytes is not None:
        suffix = importlib.machinery.EXTENSION_SUFFIXES[0]
        (tmp_path / "infomap" / f"_infomap{suffix}").write_bytes(extension_bytes)
    return subprocess.run(
        [sys.executable, "-S", "-c", CHILD, str(tmp_path)],
        capture_output=True,
        text=True,
        check=False,
    )


def test_import_without_built_extension_keeps_the_pure_python_parts(tmp_path):
    # Package metadata and `python -m infomap.merge` work before the extension
    # is built, so a missing extension is not an import error.
    result = run_copy(tmp_path)

    assert result.returncode == 0, result.stderr
    assert result.stdout.strip() == "imported False"


def test_import_reports_an_extension_that_fails_to_load(tmp_path):
    # An extension that is there but cannot load (wrong platform, a missing
    # shared library) raises its own ImportError, not a missing attribute later.
    result = run_copy(tmp_path, extension_bytes=b"not an extension module")

    assert result.returncode != 0
    assert "ImportError" in result.stderr
    assert "_infomap" in result.stderr
