"""Generate the tracked SWIG wrappers of one language, or check that they are fresh.

Shared by generate_python_swig.py and generate_r_swig.py, which hold only what
is particular to their language.
"""

import argparse
import os
import re
import shutil
import subprocess
import tempfile
from collections.abc import Callable
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
INTERFACE_FILE = REPO_ROOT / "interfaces" / "swig" / "Infomap.i"
# mk/common.mk reads the version from this line for `make doctor`.
REQUIRED_SWIG_VERSION = "4.5.1"


def _unchanged(text: str) -> str:
    return text


def _github_actions_escape(value: str) -> str:
    return (
        value.replace("%", "%25")
        .replace("\r", "%0D")
        .replace("\n", "%0A")
        .replace(":", "%3A")
    )


def _print_github_actions_error(title: str, message: str) -> None:
    if os.environ.get("GITHUB_ACTIONS") == "true":
        title = _github_actions_escape(title)
        print(f"::error title={title}::{_github_actions_escape(message)}")


def _swig_command(language: str) -> str:
    command = os.environ.get("SWIG") or shutil.which("swig") or "swig"
    output = subprocess.run(
        [command, "-version"], check=True, capture_output=True, text=True
    ).stdout
    match = re.search(r"SWIG Version\s+(\S+)", output)
    if match is None:
        raise RuntimeError(f"Could not parse SWIG version from output:\n{output}")
    if match.group(1) != REQUIRED_SWIG_VERSION:
        raise RuntimeError(
            f"Tracked {language} SWIG outputs must be generated with "
            f"SWIG {REQUIRED_SWIG_VERSION}, but got {match.group(1)} from {command}. "
            "Install the required SWIG version or point "
            f"SWIG=/path/to/swig-{REQUIRED_SWIG_VERSION}."
        )
    return command


def main(
    language: str,
    wrapper: str,
    patch_wrapper: Callable[[str], str] = _unchanged,
    patch_cpp: Callable[[str], str] = _unchanged,
) -> int:
    """Run the command line of one language's script.

    `wrapper` is the name SWIG gives the file it writes in that language. The
    patches are applied to SWIG's output before it is written or compared.
    """
    option = language.lower()
    make_target = f"make build-{option}-swig"

    parser = argparse.ArgumentParser()
    parser.add_argument(f"--{option}-out", required=True, type=Path, dest="wrapper_out")
    parser.add_argument("--cpp-out", required=True, type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix=f"infomap-{option}-swig-") as temp:
        cpp = Path(temp) / "infomap_wrap.cpp"
        command = [_swig_command(language), "-c++", f"-{option}", "-outdir", temp]
        subprocess.run([*command, "-o", str(cpp), str(INTERFACE_FILE)], check=True)
        generated = {
            args.wrapper_out: patch_wrapper(
                (Path(temp) / wrapper).read_text(encoding="utf-8")
            ),
            args.cpp_out: patch_cpp(cpp.read_text(encoding="utf-8")),
        }

    if not args.check:
        for path, text in generated.items():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
            print(f"Updated {path}")
        return 0

    stale = [
        path
        for path, text in generated.items()
        if not path.exists() or path.read_text(encoding="utf-8") != text
    ]
    if not stale:
        print("Tracked SWIG outputs are fresh.")
        return 0

    _print_github_actions_error(
        f"Tracked {language} SWIG outputs are stale",
        f"Regenerate the {language} SWIG wrapper outputs with `{make_target}` "
        "and commit the updated generated files.",
    )
    print("Tracked SWIG outputs are stale:")
    for path in stale:
        print(f"  {path}")
    print()
    print(
        "This usually means a C++ header or SWIG interface changed, "
        f"but the generated {language} wrapper files were not regenerated."
    )
    print(f"Run: {make_target}")
    print("Then commit the updated files listed above.")
    return 1
