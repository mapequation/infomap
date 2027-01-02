#!/usr/bin/env python3
"""Add the files that Rollup does not write to the staged npm package."""

import json
import shutil
from pathlib import Path

OUTPUT_DIR = Path("dist/npm/package")

KEEP_PACKAGE_FIELDS = [
    "name",
    "version",
    "description",
    "browser",
    "module",
    "publishConfig",
    "files",
    "main",
    "types",
    "type",
    "exports",
    "bin",
    "sideEffects",
    "repository",
    "keywords",
    "author",
    "maintainers",
    "license",
    "bugs",
    "homepage",
    "peerDependencies",
    "peerDependenciesMeta",
]

FILES = [
    "interfaces/js/README.md",
    "README.rst",
    "LICENSE_GPLv3.txt",
    "build/js/infomap.node.mjs",
    "build/js/infomap.cli.mjs",
]


def main():
    OUTPUT_DIR.mkdir(parents=True, exist_ok=True)

    source_package = json.loads(Path("package.json").read_text(encoding="utf-8"))
    staged_package = {
        key: source_package[key] for key in KEEP_PACKAGE_FIELDS if key in source_package
    }
    (OUTPUT_DIR / "package.json").write_text(
        json.dumps(staged_package, indent=2) + "\n", encoding="utf-8"
    )

    for path in FILES:
        shutil.copy2(path, OUTPUT_DIR)


if __name__ == "__main__":
    main()
