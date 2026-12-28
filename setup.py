import importlib.machinery
import importlib.util
import os
import sys
import sysconfig
import tomllib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext

REPO_ROOT = Path(__file__).resolve().parent
PACKAGE_DIR = REPO_ROOT / "interfaces" / "python" / "src" / "infomap"
SWIG_CPP_SOURCE = REPO_ROOT / "interfaces" / "python" / "generated" / "infomap_wrap.cpp"


def repo_rel(path: Path) -> str:
    return path.relative_to(REPO_ROOT).as_posix()


def load_build_config():
    build_config_path = REPO_ROOT / "scripts" / "build_config.py"
    spec = importlib.util.spec_from_file_location("build_config", build_config_path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def collect_cpp_sources():
    sources = [repo_rel(SWIG_CPP_SOURCE)]
    for path in sorted((REPO_ROOT / "src").rglob("*.cpp")):
        sources.append(repo_rel(path))
    return sources


def collect_dependencies():
    """What the extension is compiled from besides its sources.

    setuptools compares only sources and dependencies with the extension it has
    built, and skips the build when none of them is newer.
    """
    headers = [
        path
        for directory in ("src", "vendor")
        for suffix in ("*.h", "*.hpp")
        for path in (REPO_ROOT / directory).rglob(suffix)
    ]
    build_files = [REPO_ROOT / "setup.py", REPO_ROOT / "scripts" / "build_config.py"]
    return sorted(repo_rel(path) for path in [*headers, *build_files])


def requires_python():
    with open(REPO_ROOT / "pyproject.toml", "rb") as pyproject:
        return tomllib.load(pyproject)["project"]["requires-python"]


def use_limited_api():
    """Whether this interpreter can build and load an abi3 extension.

    Free-threaded CPython cannot load abi3 extensions, and the stable ABI is a
    CPython contract that other implementations do not provide. Those build an
    extension for their own version instead.
    """
    return sys.implementation.name == "cpython" and not sysconfig.get_config_var(
        "Py_GIL_DISABLED"
    )


def swig_warning_suppression(compiler_family):
    if compiler_family == "msvc":
        return ["/w"]
    if compiler_family in {"clang", "gnu", "unknown"}:
        return ["-w"]
    return []


def resolve_build_jobs():
    env_jobs = os.environ.get("INFOMAP_BUILD_JOBS", "").strip()
    if env_jobs.isdigit() and int(env_jobs) > 0:
        return int(env_jobs)
    return os.cpu_count() or 1


class BuildExt(build_ext):
    def get_ext_filename(self, fullname):
        # setuptools names an abi3 extension after the Python that builds it,
        # with a platform tag that only 3.15 and later import. The wheel is
        # tagged for the lowest supported Python, so keep the name that every
        # version imports.
        return build_config.abi3_extension_filename(super().get_ext_filename(fullname))

    def remove_shadowing_extensions(self, extension_path):
        # An interpreter imports an extension tagged for its own version ahead
        # of an abi3 one. A version-tagged build beside the abi3 extension
        # would stay the one that loads, and from the build directory it would
        # go into the wheel as well.
        directory, filename = os.path.split(extension_path)
        for name in build_config.shadowing_extension_names(
            filename, importlib.machinery.EXTENSION_SUFFIXES
        ):
            shadowing = os.path.join(directory, name)
            if os.path.exists(shadowing):
                self.announce(
                    f"removing {shadowing}: it would be imported instead of {filename}",
                    level=2,
                )
                os.remove(shadowing)

    def copy_extensions_to_source(self):
        super().copy_extensions_to_source()
        for ext in self.extensions:
            filename = os.path.basename(self.get_ext_filename(ext.name))
            self.remove_shadowing_extensions(PACKAGE_DIR / filename)

    def build_extensions(self):
        compiler = self.compiler
        original_compile = compiler._compile
        quiet_swig_flags = swig_warning_suppression(shared_build["compiler_family"])
        swig_source = str(SWIG_CPP_SOURCE)

        def compile_with_source_overrides(
            obj, src, ext, cc_args, extra_postargs, pp_opts
        ):
            source = os.path.abspath(src)
            compile_args = list(extra_postargs or [])
            if source == swig_source and quiet_swig_flags:
                compile_args.extend(quiet_swig_flags)
            return original_compile(obj, src, ext, cc_args, compile_args, pp_opts)

        compiler._compile = compile_with_source_overrides

        # Optional MSVC compiler launcher (e.g. "sccache"). setuptools' MSVC
        # compiler ignores CC/CXX, so the launcher-via-CXX trick that routes the
        # unix builds through sccache never reaches cl.exe. Instead prepend the
        # launcher to each cl invocation by wrapping the compiler's spawn(). The
        # link step (link.exe) is left untouched. Opt-in via env so ordinary
        # builds are byte-for-byte unchanged; a no-op unless an MSVC build asks
        # for it, and if a future setuptools stops routing compiles through
        # spawn() the build simply runs uncached rather than breaking.
        msvc_launcher = os.environ.get("INFOMAP_MSVC_COMPILER_LAUNCHER", "").split()
        original_spawn = compiler.spawn
        if msvc_launcher and getattr(compiler, "compiler_type", None) == "msvc":

            def spawn_with_launcher(cmd, **kwargs):
                if cmd and os.path.basename(str(cmd[0])).lower() in {"cl", "cl.exe"}:
                    cmd = [*msvc_launcher, *cmd]
                return original_spawn(cmd, **kwargs)

            compiler.spawn = spawn_with_launcher

        # Compile this extension's ~30 translation units concurrently.
        # setuptools' build_ext.parallel only parallelizes *across extensions*,
        # and the package ships a single extension, so we parallelize the
        # per-object compiles ourselves by overriding the compiler's compile
        # loop. Only the unix-style compiler drives compilation through the
        # _compile hook used above; MSVC has its own loop, so leave it serial.
        jobs = resolve_build_jobs()
        # Parallelizing a single extension's sources means reimplementing the
        # compiler's compile loop with distutils internals (_setup_compile /
        # _get_cc_args / _compile). Guard on their presence so a future setuptools
        # that renames or drops them simply falls back to the correct serial
        # build instead of erroring.
        parallelize = (
            jobs > 1
            and getattr(compiler, "compiler_type", None) in {"unix", "cygwin"}
            and all(
                hasattr(compiler, attr)
                for attr in ("_setup_compile", "_get_cc_args", "_compile")
            )
        )
        original_compile_method = compiler.compile

        def parallel_compile(
            sources,
            output_dir=None,
            macros=None,
            include_dirs=None,
            debug=0,
            extra_preargs=None,
            extra_postargs=None,
            depends=None,
        ):
            macros, objects, extra_postargs, pp_opts, build = compiler._setup_compile(
                output_dir, macros, include_dirs, sources, depends, extra_postargs
            )
            cc_args = compiler._get_cc_args(pp_opts, debug, extra_preargs)

            def compile_one(obj):
                try:
                    src, ext = build[obj]
                except KeyError:
                    return
                compiler._compile(obj, src, ext, cc_args, extra_postargs, pp_opts)

            with ThreadPoolExecutor(max_workers=jobs) as executor:
                # Iterate results so the first compile error propagates.
                for _ in executor.map(compile_one, objects):
                    pass
            return objects

        if parallelize:
            compiler.compile = parallel_compile
        try:
            super().build_extensions()
        finally:
            compiler._compile = original_compile
            compiler.spawn = original_spawn
            if parallelize:
                compiler.compile = original_compile_method
        for ext in self.extensions:
            self.remove_shadowing_extensions(self.get_ext_fullpath(ext.name))


build_config = load_build_config()
resolve_build_config = build_config.resolve_build_config
norm_openmp = build_config._norm_openmp
requested_build_compiler = os.environ.get("CXX", "")
if sys.platform == "win32" and requested_build_compiler in {"", "c++"}:
    default_build_compiler = "cl"
else:
    default_build_compiler = requested_build_compiler or "c++"

shared_build = resolve_build_config(
    mode=os.environ.get("MODE", "release"),
    openmp=norm_openmp(os.environ.get("OPENMP", "1")),
    compiler=default_build_compiler,
    cppflags=os.environ.get("CPPFLAGS", ""),
    cxxflags=os.environ.get("CXXFLAGS", ""),
    ldflags=os.environ.get("LDFLAGS", ""),
    deployment_target=os.environ.get("MACOSX_DEPLOYMENT_TARGET", ""),
    platform_name=sys.platform,
    native_arch=norm_openmp(os.environ.get("NATIVE_ARCH", "0")),
    features=os.environ.get("FEATURES", ""),
)

compiler_args = [arg.replace('\\"', '"') for arg in shared_build["compile_flags"]]
link_args = list(shared_build["link_flags"])

# setuptools puts Python's own CFLAGS ahead of these, and they carry -g. The
# debug sections that leaves in a release build are twenty times the size of
# the code (about 80 MB of an 85 MB Linux extension), so turn them off. First
# in the list, so that a -g in CXXFLAGS still wins.
if shared_build["mode"] == "release" and shared_build["compiler_family"] != "msvc":
    compiler_args.insert(0, "-g0")

define_macros = [
    ("AS_LIB", None),
    ("PYTHON", None),
]

if sys.platform == "win32":
    define_macros.append(("NOMINMAX", None))

# One extension for the lowest supported Python and every later one: built
# against that version's limited API and tagged abi3, so a release ships one
# wheel per platform instead of one per Python version.
limited_api = use_limited_api()
setup_options = {}
if limited_api:
    limited_api_settings = build_config.python_limited_api(requires_python())
    define_macros.append(("Py_LIMITED_API", limited_api_settings["macro"]))
    setup_options["bdist_wheel"] = {"py_limited_api": limited_api_settings["tag"]}


setup(
    cmdclass={"build_ext": BuildExt},
    options=setup_options,
    ext_modules=[
        Extension(
            "infomap._infomap",
            sources=collect_cpp_sources(),
            depends=collect_dependencies(),
            include_dirs=[
                repo_rel(REPO_ROOT),
                repo_rel(REPO_ROOT / "src"),
                repo_rel(REPO_ROOT / "vendor" / "nlohmann_json" / "include"),
                repo_rel(REPO_ROOT / "vendor" / "fmt" / "include"),
            ],
            define_macros=define_macros,
            py_limited_api=limited_api,
            language="c++",
            extra_compile_args=compiler_args,
            extra_link_args=link_args,
        )
    ],
)
