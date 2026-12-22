#!/usr/bin/env python3

import argparse
import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

# Single source of truth for the C++ language standard across every build
# surface: the native/Python flag lists below embed it, and the JS/Emscripten
# build reads it back via the `field` / `make-export` interfaces. Bump here only.
# C++14 because igraph vendors src/ and compiles it as C++14. The R package keeps
# CXX_STD = CXX17, which compiles the same sources.
CXX_STANDARD = "c++14"


FEATURE_REGISTRY = {
    "simd-log": {
        "define": "INFOMAP_USE_SIMD_LOG",
        "description": "Batch plogp's log2 calls through an inlined SIMD polynomial.",
        "requires": [],
        "conflicts": [],
    },
    "regularized-multilayer": {
        "define": "INFOMAP_FEATURE_REGULARIZED_MULTILAYER",
        "description": "Enable experimental regularized flow for multilayer networks.",
        "requires": [],
        "conflicts": [],
    },
    "lossy-map-equation": {
        "define": "INFOMAP_FEATURE_LOSSY_MAP_EQUATION",
        "description": "Enable the experimental lossy map equation (noise modules, rate-distortion objective).",
        "requires": [],
        "conflicts": [],
    },
    "metadata-encoding": {
        "define": "INFOMAP_FEATURE_METADATA_ENCODING",
        "description": "Enable the experimental metadata-dependent encoding of random walks as an objective.",
        "requires": [],
        "conflicts": [],
    },
    "test-feature": {
        "define": "INFOMAP_FEATURE_TEST_FEATURE",
        "description": "Internal canary used to verify compile-time feature gates.",
        "requires": [],
        "conflicts": [],
    },
}


def _split_flags(value):
    if not value:
        return []
    return shlex.split(value)


def _dedupe(items):
    seen = set()
    ordered = []
    for item in items:
        if not item or item in seen:
            continue
        seen.add(item)
        ordered.append(item)
    return ordered


def _norm_openmp(value):
    return str(value).lower() not in {"0", "false", "off", "no"}


def _compiler_version(compiler):
    try:
        completed = subprocess.run(
            shlex.split(compiler) + ["--version"],
            check=False,
            capture_output=True,
            text=True,
        )
    except OSError:
        return ""
    return (completed.stdout or completed.stderr or "").lower()


def _gcc_major_version(compiler):
    # Major version from the first line of `g++ --version`, e.g.
    # "g++ (Ubuntu 13.2.0-23ubuntu4) 13.2.0" -> 13. None when it cannot be read.
    first_line = _compiler_version(compiler).splitlines()[:1]
    versions = (
        re.findall(r"\b(\d+)\.\d+(?:\.\d+)?\b", first_line[0]) if first_line else []
    )
    return int(versions[-1]) if versions else None


def _compiler_command_basename(compiler):
    compiler = (compiler or "").strip()
    if not compiler:
        return ""

    stripped = compiler.strip("\"'")
    if ("\\" in stripped or "/" in stripped) and stripped.lower().endswith(".exe"):
        return Path(stripped.replace("\\", "/")).stem.lower()

    try:
        first_token = shlex.split(compiler)[0]
    except (ValueError, IndexError):
        first_token = stripped

    return Path(first_token).stem.lower()


def _compiler_family(compiler):
    version = _compiler_version(compiler)
    compiler_name = _compiler_command_basename(compiler)
    if "clang-cl" in compiler_name or compiler_name == "cl":
        return "msvc"
    if "clang" in version or "clang" in compiler_name:
        return "clang"
    if "gcc" in version or "g++" in compiler_name or "mingw" in version:
        return "gnu"
    if "microsoft" in version or "msvc" in version:
        return "msvc"
    return "unknown"


def _compiler_family_for_platform(compiler, platform_name):
    compiler_family = _compiler_family(compiler)
    if platform_name != "win32":
        return compiler_family

    compiler_name = _compiler_command_basename(compiler)
    if compiler_family == "msvc":
        return "msvc"
    if compiler_name in {"gcc", "g++"} or "mingw" in compiler_name:
        return "gnu"
    if compiler_name in {"clang", "clang++"}:
        return "clang"
    return "msvc"


def _brew_prefix(package=None):
    brew = shutil_which("brew")
    if not brew:
        return ""
    command = [brew, "--prefix"]
    if package:
        command.append(package)
    try:
        completed = subprocess.run(command, check=True, capture_output=True, text=True)
    except (OSError, subprocess.CalledProcessError):
        return ""
    return completed.stdout.strip()


def shutil_which(name):
    for directory in os.environ.get("PATH", "").split(os.pathsep):
        candidate = Path(directory) / name
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return str(candidate)
    return None


def _base_compile_flags(compiler_family, gcc_major_version=None):
    if compiler_family == "msvc":
        # /utf-8 sets the source AND execution charset to UTF-8. Required by
        # vendored {fmt} >= 11 (a static_assert in fmt/base.h fails on MSVC
        # otherwise), and it makes the Unicode pretty-output literals (•, →, ╰─)
        # encode correctly. mingw-gcc (R/Windows) and clang/Emscripten (JS)
        # already use a UTF-8 source charset, so this is MSVC-only.
        return [f"/std:{CXX_STANDARD}", "/utf-8"]

    flags = [
        "-Wall",
        "-Wextra",
        "-pedantic",
        "-Wnon-virtual-dtor",
        f"-std={CXX_STANDARD}",
    ]
    if compiler_family == "clang":
        flags.append("-Wshadow")
        # Clang and GCC accept some C++17 syntax (structured bindings, if constexpr)
        # in C++14 mode with only a warning; make it an error so it cannot slip in.
        flags.append("-Werror=c++17-extensions")
    elif compiler_family == "gnu":
        # GCC's plain -Wshadow flags constructor/method parameters that shadow a
        # member (the pervasive `Foo(double flow) : flow(flow)` idiom), emitting
        # thousands of header warnings clang deliberately ignores. -Wshadow=local
        # matches clang: warn on a local shadowing another local/parameter, not on
        # field shadowing — keeping the useful detection without the noise.
        flags.append("-Wshadow=local")
        # GCC only has -Wc++17-extensions from 12 on; an older one rejects the flag.
        if gcc_major_version is not None and gcc_major_version >= 12:
            flags.append("-Werror=c++17-extensions")
    return flags


def _mode_compile_flags(mode, compiler_family):
    if mode == "debug":
        if compiler_family == "msvc":
            return ["/Od", "/Zi"]
        return ["-O0", "-g"]

    if compiler_family == "msvc":
        return ["/O2"]
    return ["-O3"]


def _native_arch_compile_flags(compiler_family):
    if compiler_family in {"clang", "gnu"}:
        return ["-march=native", "-flto", "-funroll-loops"]
    return []


def _native_arch_link_flags(compiler_family):
    if compiler_family in {"clang", "gnu"}:
        return ["-flto"]
    return []


def _normalize_features(features):
    if not features:
        return []
    if isinstance(features, str):
        candidates = features.replace(",", " ").split()
    else:
        candidates = list(features)

    requested = set()
    for feature in candidates:
        feature = str(feature).strip()
        if not feature:
            continue
        if feature not in FEATURE_REGISTRY:
            known = ", ".join(sorted(FEATURE_REGISTRY))
            raise ValueError(f"Unknown feature '{feature}'. Known features: {known}.")
        requested.add(feature)
    return [feature for feature in FEATURE_REGISTRY if feature in requested]


def _validate_features(features):
    enabled = set(features)
    for feature in features:
        spec = FEATURE_REGISTRY[feature]
        missing = [
            dependency for dependency in spec["requires"] if dependency not in enabled
        ]
        if missing:
            raise ValueError(f"Feature '{feature}' requires: {', '.join(missing)}.")
        conflicts = [conflict for conflict in spec["conflicts"] if conflict in enabled]
        if conflicts:
            raise ValueError(
                f"Feature '{feature}' conflicts with: {', '.join(conflicts)}."
            )


def _define_flag(compiler_family, define):
    if compiler_family == "msvc":
        return f"/D{define}=1"
    return f"-D{define}=1"


def _define_string_flag(compiler_family, define, value):
    if compiler_family == "msvc":
        return f'/D{define}=\\"{value}\\"'
    return f'-D{define}=\\"{value}\\"'


def _feature_compile_flags(compiler_family, features):
    flags = [
        _define_flag(compiler_family, FEATURE_REGISTRY[feature]["define"])
        for feature in features
    ]
    if features:
        flags.append(
            _define_string_flag(
                compiler_family,
                "INFOMAP_ENABLED_FEATURES",
                ",".join(features),
            )
        )
    return flags


def _feature_definitions(features):
    definitions = [f"{FEATURE_REGISTRY[feature]['define']}=1" for feature in features]
    if features:
        definitions.append(f'INFOMAP_ENABLED_FEATURES="{",".join(features)}"')
    return definitions


def python_limited_api(requires_python):
    """The limited-API settings of a Python extension that supports `requires_python`.

    An extension built against the limited API of the lowest supported Python
    loads on that version and on every later one, so one wheel per platform
    serves them all. Returns the Py_LIMITED_API macro value and the wheel's
    Python tag for the floor that a '>=3.N' specifier declares.
    """
    match = re.fullmatch(r">=\s*(\d+)\.(\d+)", requires_python.strip())
    if match is None:
        raise ValueError(
            f"Cannot read a Python floor from requires-python = {requires_python!r}. "
            "The extension builds against the limited API of the lowest supported "
            "Python, so the specifier has to be of the form '>=3.N'."
        )
    major, minor = int(match.group(1)), int(match.group(2))
    return {"macro": f"0x{major:02X}{minor:02X}0000", "tag": f"cp{major}{minor}"}


def abi3_extension_filename(filename):
    """The name under which every Python with a stable ABI imports `filename`.

    Python 3.15 also imports an abi3 extension whose suffix names the platform,
    such as '.abi3-x86_64-linux-gnu.so', and setuptools gives the extension
    that name when it builds on such a Python. Older versions look only for
    '.abi3.so', so they cannot import the file although the wheel's tag says
    they can. Returns the name without the platform; any other name, such as
    Windows' '.pyd' or a version-tagged one, comes back unchanged.
    """
    return re.sub(r"\.abi3-[^./\\]+(\.[^./\\]+)$", r".abi3\1", filename)


def shadowing_extension_names(filename, extension_suffixes):
    """The file names an interpreter imports in preference to the extension `filename`.

    `extension_suffixes` is the interpreter's
    importlib.machinery.EXTENSION_SUFFIXES, most preferred first. The suffix
    tagged for the interpreter's own version comes before the abi3 one, so a
    version-tagged build beside an abi3 build is the one that loads. Returns
    nothing for a file name that has none of the suffixes, such as one built
    for another platform.
    """
    stem = filename.split(".", 1)[0]
    preferred = []
    for suffix in extension_suffixes:
        if stem + suffix == filename:
            return preferred
        preferred.append(stem + suffix)
    return []


def resolve_build_config(
    *,
    mode="release",
    openmp=True,
    compiler="c++",
    cppflags="",
    cxxflags="",
    ldflags="",
    deployment_target="",
    platform_name=None,
    native_arch=False,
    features=None,
):
    platform_name = platform_name or sys.platform
    compiler_family = _compiler_family_for_platform(compiler, platform_name)
    is_darwin = platform_name in {"darwin", "Darwin"}
    enabled_features = _normalize_features(features)
    _validate_features(enabled_features)

    brew_prefix = _brew_prefix() if is_darwin else ""
    libomp_prefix = _brew_prefix("libomp") if is_darwin else ""

    gcc_major_version = (
        _gcc_major_version(compiler) if compiler_family == "gnu" else None
    )
    base_compile_flags = _base_compile_flags(compiler_family, gcc_major_version)
    mode_compile_flags = _mode_compile_flags(mode, compiler_family)
    native_compile_flags = (
        _native_arch_compile_flags(compiler_family)
        if native_arch and mode == "release"
        else []
    )
    native_link_flags = (
        _native_arch_link_flags(compiler_family)
        if native_arch and mode == "release"
        else []
    )
    feature_compile_flags = _feature_compile_flags(compiler_family, enabled_features)

    platform_compile_flags = []
    platform_link_flags = []
    if brew_prefix:
        platform_compile_flags.append(f"-I{brew_prefix}/include")
        platform_link_flags.append(f"-L{brew_prefix}/lib")

    if deployment_target and is_darwin:
        deployment_flag = f"-mmacosx-version-min={deployment_target}"
        platform_compile_flags.append(deployment_flag)
        platform_link_flags.append(deployment_flag)

    openmp_compile_flags = []
    openmp_link_flags = []
    # Everything a translation unit needs in order to see OpenMP, including the
    # header search path: consumers of the library branch on _OPENMP too, so these
    # have to travel with the interface rather than staying with the core's own
    # compile line. The libomp include path is therefore recorded twice on purpose --
    # here for the propagated OpenMP surface, and in platform_compile_flags for the
    # core's own compile line, which is assembled from those instead.
    openmp_interface_compile_flags = []
    if openmp:
        if compiler_family == "clang":
            openmp_compile_flags.extend(["-Xpreprocessor", "-fopenmp"])
            openmp_link_flags.append("-lomp")
            if libomp_prefix:
                openmp_interface_compile_flags.append(f"-I{libomp_prefix}/include")
                platform_compile_flags.append(f"-I{libomp_prefix}/include")
                platform_link_flags.append(f"-L{libomp_prefix}/lib")
        elif compiler_family in {"gnu", "unknown"}:
            openmp_compile_flags.append("-fopenmp")
            openmp_link_flags.append("-fopenmp")

    cmake_compile_flags = _dedupe(
        base_compile_flags
        + mode_compile_flags
        + native_compile_flags
        + openmp_compile_flags
        + platform_compile_flags
        + _split_flags(cppflags)
        + _split_flags(cxxflags)
    )
    # The flow invariant checks (InfomapBase::checkInvariants) are on in debug builds. CMake
    # sets the define itself, PUBLIC on infomap_core, so it is not in cmake_compile_flags.
    debug_compile_flags = (
        [_define_flag(compiler_family, "INFOMAP_CHECK_INVARIANTS")]
        if mode == "debug"
        else []
    )
    compile_flags = _dedupe(
        cmake_compile_flags + feature_compile_flags + debug_compile_flags
    )
    link_flags = _dedupe(
        platform_link_flags
        + native_link_flags
        + openmp_link_flags
        + _split_flags(ldflags)
    )

    return {
        "mode": mode,
        "cxx_standard": CXX_STANDARD,
        "openmp": bool(openmp),
        # Report native_arch as effective only when flags were actually emitted —
        # i.e. release mode AND a compiler family that we know how to tune
        # (clang/gnu). For MSVC or unknown toolchains the request is silently
        # ignored, and the reported field stays false to match reality.
        "native_arch": bool(native_compile_flags),
        "enabled_features": enabled_features,
        "enabled_feature_defines": _feature_definitions(enabled_features),
        "platform": platform_name,
        "compiler": compiler,
        "compiler_family": compiler_family,
        "brew_prefix": brew_prefix,
        "libomp_prefix": libomp_prefix,
        "deployment_target": deployment_target,
        "cmake_compile_flags": cmake_compile_flags,
        "cmake_openmp_compile_flags": _dedupe(
            openmp_compile_flags + openmp_interface_compile_flags
        ),
        "compile_flags": compile_flags,
        "link_flags": link_flags,
    }


def _field_value(config, field):
    value = config[field]
    if isinstance(value, list):
        return " ".join(value)
    if isinstance(value, bool):
        return "1" if value else "0"
    return str(value)


# Maps each Make variable to the config field that supplies its value. Used by
# the `make-export` format so the Makefile can resolve the whole build config in
# a single invocation instead of one process per field.
MAKE_EXPORT_FIELDS = (
    ("BUILD_CONFIG_MODE", "mode"),
    ("BUILD_CONFIG_CXX_STANDARD", "cxx_standard"),
    ("BUILD_CONFIG_OPENMP", "openmp"),
    ("BUILD_CONFIG_ENABLED_FEATURES", "enabled_features"),
    ("BUILD_CONFIG_PLATFORM", "platform"),
    ("BUILD_CONFIG_COMPILER", "compiler"),
    ("BUILD_CONFIG_COMPILER_FAMILY", "compiler_family"),
    ("BUILD_CONFIG_BREW_PREFIX", "brew_prefix"),
    ("BUILD_CONFIG_LIBOMP_PREFIX", "libomp_prefix"),
    ("BUILD_CONFIG_DEPLOYMENT_TARGET", "deployment_target"),
    ("NATIVE_CXXFLAGS", "compile_flags"),
    ("NATIVE_LDFLAGS", "link_flags"),
)


def _make_export(config):
    lines = []
    for make_var, field in MAKE_EXPORT_FIELDS:
        # Escape characters Make would otherwise interpret on `include`: `$`
        # (variable expansion) and `#` (starts a comment, truncating the value).
        # Flag/path values can contain either via user CPPFLAGS/CXXFLAGS/paths.
        value = _field_value(config, field).replace("$", "$$").replace("#", "\\#")
        lines.append(f"{make_var} := {value}")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("format", choices=["json", "field", "make-export"])
    parser.add_argument(
        "--field",
        choices=[
            "mode",
            "cxx_standard",
            "openmp",
            "native_arch",
            "enabled_features",
            "enabled_feature_defines",
            "platform",
            "compiler",
            "compiler_family",
            "brew_prefix",
            "libomp_prefix",
            "deployment_target",
            "cmake_compile_flags",
            "cmake_openmp_compile_flags",
            "compile_flags",
            "link_flags",
        ],
    )
    parser.add_argument("--mode", default="release", choices=["release", "debug"])
    parser.add_argument("--openmp", default="1")
    parser.add_argument("--native-arch", default="0")
    parser.add_argument("--features", default="")
    parser.add_argument("--compiler", default="c++")
    parser.add_argument("--cppflags", default=os.environ.get("CPPFLAGS", ""))
    parser.add_argument("--cxxflags", default=os.environ.get("CXXFLAGS", ""))
    parser.add_argument("--ldflags", default=os.environ.get("LDFLAGS", ""))
    parser.add_argument(
        "--deployment-target", default=os.environ.get("MACOSX_DEPLOYMENT_TARGET", "")
    )
    parser.add_argument("--platform", default=sys.platform)
    args = parser.parse_args()

    try:
        config = resolve_build_config(
            mode=args.mode,
            openmp=_norm_openmp(args.openmp),
            compiler=args.compiler,
            cppflags=args.cppflags,
            cxxflags=args.cxxflags,
            ldflags=args.ldflags,
            deployment_target=args.deployment_target,
            platform_name=args.platform,
            native_arch=_norm_openmp(args.native_arch),
            features=args.features,
        )
    except ValueError as error:
        parser.error(str(error))

    if args.format == "json":
        json.dump(config, sys.stdout)
        sys.stdout.write("\n")
    elif args.format == "make-export":
        sys.stdout.write(_make_export(config))
        sys.stdout.write("\n")
    else:
        if not args.field:
            parser.error("--field is required when format=field")
        sys.stdout.write(_field_value(config, args.field))
        sys.stdout.write("\n")


if __name__ == "__main__":
    main()
