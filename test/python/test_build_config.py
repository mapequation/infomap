import ast
import importlib.util
import re
import sys
import sysconfig
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
BUILD_CONFIG_PATH = REPO_ROOT / "scripts" / "build_config.py"
PYTHON_MK_PATH = REPO_ROOT / "mk" / "python.mk"
SETUP_PY_PATH = REPO_ROOT / "setup.py"


def load_build_config():
    spec = importlib.util.spec_from_file_location("build_config", BUILD_CONFIG_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


build_config = load_build_config()
resolve_build_config = build_config.resolve_build_config


def test_gnu_rejects_cxx17_syntax_only_where_gcc_has_the_flag(monkeypatch):
    # -Wc++17-extensions exists from GCC 12; an older GCC rejects the -Werror= form.
    for version_line, expected in (
        ("g++ (Ubuntu 13.2.0-23ubuntu4) 13.2.0", True),
        ("x86_64-w64-mingw32-g++.exe (Rev2, Built by MSYS2 project) 12.1.0", True),
        ("g++ (GCC) 11.4.0", False),
        ("", False),
    ):
        monkeypatch.setattr(
            build_config,
            "_compiler_version",
            lambda compiler, line=version_line: line.lower(),
        )
        config = resolve_build_config(
            platform_name="linux", compiler="g++", openmp=False
        )

        assert config["compiler_family"] == "gnu"
        assert ("-Werror=c++17-extensions" in config["compile_flags"]) is expected, (
            version_line
        )


def test_windows_cl_exe_uses_msvc_flags():
    config = resolve_build_config(platform_name="win32", compiler="cl.exe", openmp=True)

    assert config["compiler_family"] == "msvc"
    assert "/std:c++14" in config["compile_flags"]
    # Required by vendored {fmt} >= 11 (static_assert in fmt/base.h on MSVC).
    assert "/utf-8" in config["compile_flags"]
    assert "-Wextra" not in config["compile_flags"]
    assert "-fopenmp" not in config["compile_flags"]


def test_windows_quoted_cl_path_uses_msvc_flags():
    compiler = (
        '"C:\\Program Files\\Microsoft Visual Studio\\2022\\Enterprise\\VC\\Tools\\MSVC\\'
        '14.44.35207\\bin\\HostX86\\x64\\cl.exe"'
    )
    config = resolve_build_config(platform_name="win32", compiler=compiler, openmp=True)

    assert config["compiler_family"] == "msvc"
    assert "/std:c++14" in config["compile_flags"]
    assert "-Wextra" not in config["compile_flags"]
    assert "-fopenmp" not in config["compile_flags"]


def test_windows_unknown_compiler_defaults_to_msvc_flags():
    config = resolve_build_config(platform_name="win32", compiler="c++", openmp=True)

    assert config["compiler_family"] == "msvc"
    assert "/std:c++14" in config["compile_flags"]
    assert "-Wextra" not in config["compile_flags"]
    assert "-fopenmp" not in config["compile_flags"]


def test_clang_debug_and_release_share_warning_policy():
    debug_config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="debug",
        openmp=False,
    )
    release_config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="release",
        openmp=False,
    )

    for flag in [
        "-Wall",
        "-Wextra",
        "-Wshadow",
        "-pedantic",
        "-Wnon-virtual-dtor",
        "-std=c++14",
    ]:
        assert flag in debug_config["compile_flags"]
        assert flag in release_config["compile_flags"]

    assert "-O0" in debug_config["compile_flags"]
    assert "-g" in debug_config["compile_flags"]
    assert "-O3" in release_config["compile_flags"]


def test_debug_builds_compile_in_the_flow_invariants():
    # CMake sets the define itself, so only the Make and setuptools flags carry it.
    configs = {
        mode: resolve_build_config(
            platform_name="linux", compiler="clang++", mode=mode, openmp=False
        )
        for mode in ("debug", "release")
    }
    define = "-DINFOMAP_CHECK_INVARIANTS=1"
    assert define in configs["debug"]["compile_flags"]
    assert define not in configs["debug"]["cmake_compile_flags"]
    assert define not in configs["release"]["compile_flags"]


def test_clang_without_openmp_drops_openmp_flags():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="release",
        openmp=False,
    )

    assert "-Xpreprocessor" not in config["compile_flags"]
    assert "-fopenmp" not in config["compile_flags"]
    assert "-lomp" not in config["link_flags"]


def test_features_are_disabled_by_default():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="release",
        openmp=False,
    )

    assert config["enabled_features"] == []
    assert config["enabled_feature_defines"] == []
    assert "-DINFOMAP_USE_SIMD_LOG=1" not in config["compile_flags"]
    assert "-DINFOMAP_FEATURE_REGULARIZED_MULTILAYER=1" not in config["compile_flags"]
    assert "-DINFOMAP_FEATURE_TEST_FEATURE=1" not in config["compile_flags"]
    assert "INFOMAP_ENABLED_FEATURES" not in " ".join(config["compile_flags"])


def test_explicit_feature_emits_compile_define():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="release",
        openmp=False,
        features=["test-feature"],
    )

    assert config["enabled_features"] == ["test-feature"]
    assert config["enabled_feature_defines"] == [
        "INFOMAP_FEATURE_TEST_FEATURE=1",
        'INFOMAP_ENABLED_FEATURES="test-feature"',
    ]
    assert "-DINFOMAP_FEATURE_TEST_FEATURE=1" in config["compile_flags"]
    assert '-DINFOMAP_ENABLED_FEATURES=\\"test-feature\\"' in config["compile_flags"]
    assert "-DINFOMAP_FEATURE_TEST_FEATURE=1" not in config["cmake_compile_flags"]
    assert "INFOMAP_ENABLED_FEATURES" not in " ".join(config["cmake_compile_flags"])


def test_simd_log_is_feature():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="release",
        openmp=False,
        features=["simd-log"],
    )

    assert config["enabled_features"] == ["simd-log"]
    assert config["enabled_feature_defines"] == [
        "INFOMAP_USE_SIMD_LOG=1",
        'INFOMAP_ENABLED_FEATURES="simd-log"',
    ]
    assert "-DINFOMAP_USE_SIMD_LOG=1" in config["compile_flags"]
    assert '-DINFOMAP_ENABLED_FEATURES=\\"simd-log\\"' in config["compile_flags"]


def test_regularized_multilayer_is_feature():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="release",
        openmp=False,
        features=["regularized-multilayer"],
    )

    assert config["enabled_features"] == ["regularized-multilayer"]
    assert config["enabled_feature_defines"] == [
        "INFOMAP_FEATURE_REGULARIZED_MULTILAYER=1",
        'INFOMAP_ENABLED_FEATURES="regularized-multilayer"',
    ]
    assert "-DINFOMAP_FEATURE_REGULARIZED_MULTILAYER=1" in config["compile_flags"]
    assert (
        '-DINFOMAP_ENABLED_FEATURES=\\"regularized-multilayer\\"'
        in config["compile_flags"]
    )


def test_features_use_registry_order():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        mode="release",
        openmp=False,
        features="test-feature,regularized-multilayer,simd-log",
    )

    assert config["enabled_features"] == [
        "simd-log",
        "regularized-multilayer",
        "test-feature",
    ]
    assert config["enabled_feature_defines"][-1] == (
        'INFOMAP_ENABLED_FEATURES="simd-log,regularized-multilayer,test-feature"'
    )


def test_explicit_feature_uses_msvc_define_syntax():
    config = resolve_build_config(
        platform_name="win32",
        compiler="cl.exe",
        openmp=False,
        features="test-feature",
    )

    assert config["enabled_features"] == ["test-feature"]
    assert config["enabled_feature_defines"] == [
        "INFOMAP_FEATURE_TEST_FEATURE=1",
        'INFOMAP_ENABLED_FEATURES="test-feature"',
    ]
    assert "/DINFOMAP_FEATURE_TEST_FEATURE=1" in config["compile_flags"]
    assert '/DINFOMAP_ENABLED_FEATURES=\\"test-feature\\"' in config["compile_flags"]


def test_unknown_feature_fails_early():
    try:
        resolve_build_config(
            platform_name="linux",
            compiler="clang++",
            openmp=False,
            features=["unknown-feature"],
        )
    except ValueError as error:
        assert "Unknown feature 'unknown-feature'" in str(error)
    else:
        raise AssertionError("unknown feature did not fail")


def test_python_make_build_env_passes_features():
    python_mk = PYTHON_MK_PATH.read_text(encoding="utf-8")

    assert 'FEATURES="$(FEATURES)"' in python_mk


def test_python_make_build_env_passes_build_jobs():
    python_mk = PYTHON_MK_PATH.read_text(encoding="utf-8")

    assert 'INFOMAP_BUILD_JOBS="$(JOBS)"' in python_mk


def test_make_export_matches_per_field_values():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        openmp=True,
    )

    lines = build_config._make_export(config).splitlines()

    # One assignment per mapped field, each a parseable Make assignment.
    assert len(lines) == len(build_config.MAKE_EXPORT_FIELDS)
    rendered = {}
    for line in lines:
        name, sep, value = line.partition(" := ")
        assert sep, f"not a Make assignment: {line!r}"
        assert re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", name), name
        rendered[name] = value

    # Values must equal the prior per-field rendering (with `$` escaped).
    for make_var, field in build_config.MAKE_EXPORT_FIELDS:
        expected = build_config._field_value(config, field).replace("$", "$$")
        assert rendered[make_var] == expected


def test_make_export_escapes_dollar_signs():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        openmp=False,
        cxxflags="-DPATH=$ORIGIN",
    )

    raw = build_config._field_value(config, "compile_flags")
    assert "$ORIGIN" in raw and "$$" not in raw

    # On `include`, an unescaped `$` would be expanded by Make, so it is doubled.
    assert "$$ORIGIN" in build_config._make_export(config)


def test_make_export_escapes_hash():
    config = resolve_build_config(
        platform_name="linux",
        compiler="clang++",
        openmp=False,
        cxxflags="-DTAG=a#b",
    )

    raw = build_config._field_value(config, "compile_flags")
    assert "a#b" in raw

    # An unescaped `#` would start a Make comment on `include`, truncating the
    # value, so it is backslash-escaped.
    assert "a\\#b" in build_config._make_export(config)


def test_setup_py_passes_features_env_to_build_config():
    setup_tree = ast.parse(SETUP_PY_PATH.read_text(encoding="utf-8"))

    resolve_calls = [
        node
        for node in ast.walk(setup_tree)
        if isinstance(node, ast.Call)
        and isinstance(node.func, ast.Name)
        and node.func.id == "resolve_build_config"
    ]

    assert len(resolve_calls) == 1
    feature_keywords = [
        keyword for keyword in resolve_calls[0].keywords if keyword.arg == "features"
    ]
    assert len(feature_keywords) == 1
    feature_value = feature_keywords[0].value
    assert isinstance(feature_value, ast.Call)
    assert isinstance(feature_value.func, ast.Attribute)
    assert feature_value.func.attr == "get"
    assert isinstance(feature_value.func.value, ast.Attribute)
    assert feature_value.func.value.attr == "environ"
    assert isinstance(feature_value.func.value.value, ast.Name)
    assert feature_value.func.value.value.id == "os"
    assert [arg.value for arg in feature_value.args] == ["FEATURES", ""]


def test_setup_py_unescapes_string_defines_for_setuptools():
    setup_py = SETUP_PY_PATH.read_text(encoding="utf-8")

    assert (
        "arg.replace('\\\\\"', '\"') for arg in shared_build[\"compile_flags\"]"
        in setup_py
    )


def test_limited_api_follows_the_python_floor():
    assert build_config.python_limited_api(">=3.11") == {
        "macro": "0x030B0000",
        "tag": "cp311",
    }
    assert build_config.python_limited_api(">= 3.12") == {
        "macro": "0x030C0000",
        "tag": "cp312",
    }


@pytest.mark.parametrize("specifier", ["", ">=3", ">=3.11,<4", "~=3.11", "==3.11.*"])
def test_limited_api_refuses_a_floor_it_cannot_read(specifier):
    # Guessing would tag the wheel for a Python the package does not support,
    # or build against a limited API newer than the floor.
    with pytest.raises(ValueError, match=r"'>=3\.N'"):
        build_config.python_limited_api(specifier)


@pytest.mark.parametrize(
    ("built", "portable"),
    [
        ("infomap/_infomap.abi3-x86_64-linux-gnu.so", "infomap/_infomap.abi3.so"),
        ("infomap/_infomap.abi3-aarch64-linux-gnu.so", "infomap/_infomap.abi3.so"),
        ("infomap/_infomap.abi3-darwin.so", "infomap/_infomap.abi3.so"),
        ("infomap/_infomap.abi3.so", "infomap/_infomap.abi3.so"),
        ("infomap\\_infomap.pyd", "infomap\\_infomap.pyd"),
        (
            "infomap/_infomap.cpython-314t-x86_64-linux-gnu.so",
            "infomap/_infomap.cpython-314t-x86_64-linux-gnu.so",
        ),
    ],
)
def test_the_abi3_extension_keeps_the_name_every_python_imports(built, portable):
    # Python 3.14 and older do not look for the platform-tagged name, so a
    # wheel that carries it imports only on the versions that do.
    assert build_config.abi3_extension_filename(built) == portable


def test_a_version_tagged_extension_shadows_the_abi3_one():
    linux = [".cpython-313-x86_64-linux-gnu.so", ".abi3.so", ".so"]
    linux_with_platform_tag = [
        ".cpython-315-x86_64-linux-gnu.so",
        ".abi3-x86_64-linux-gnu.so",
        ".abi3.so",
        ".so",
    ]
    windows = [".cp313-win_amd64.pyd", ".pyd"]

    assert build_config.shadowing_extension_names(
        "_infomap.abi3.so", linux_with_platform_tag
    ) == [
        "_infomap.cpython-315-x86_64-linux-gnu.so",
        "_infomap.abi3-x86_64-linux-gnu.so",
    ]

    assert build_config.shadowing_extension_names("_infomap.abi3.so", linux) == [
        "_infomap.cpython-313-x86_64-linux-gnu.so"
    ]
    assert build_config.shadowing_extension_names("_infomap.pyd", windows) == [
        "_infomap.cp313-win_amd64.pyd"
    ]
    # Nothing comes before the interpreter's own version tag.
    assert (
        build_config.shadowing_extension_names(
            "_infomap.cpython-313-x86_64-linux-gnu.so", linux
        )
        == []
    )
    # Built for another interpreter: this one imports none of its neighbours
    # in its place, so there is nothing to report.
    assert (
        build_config.shadowing_extension_names(
            "_infomap.cpython-313t-x86_64-linux-gnu.so", linux
        )
        == []
    )


def test_the_installed_extension_is_abi3():
    if sys.implementation.name != "cpython" or sysconfig.get_config_var(
        "Py_GIL_DISABLED"
    ):
        pytest.skip("only CPython with the GIL loads abi3 extensions")

    import infomap._infomap as extension

    name = Path(extension.__file__).name
    expected = "_infomap.pyd" if sys.platform == "win32" else "_infomap.abi3.so"
    assert name == expected, (
        f"infomap loads {extension.__file__}, which is not an abi3 extension. "
        "Rebuild it with `make dev-python-install`."
    )
