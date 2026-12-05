#!/usr/bin/env python3
"""Package the usd-core Pyodide 314 wheel, published as grill-usd-core.

Consumes a USD install tree produced by ``build_spike.py --build-target install``
(cross-built for Emscripten / Pyodide 314) and produces a
``grill_usd_core-<ver>-cp314-cp314-pyemscripten_2026_0_wasm32.whl`` that ships
the C++ core once as a vendored ``.libs/libusd_ms.so`` shared side module, with
thin ``_*.so`` extension modules dynamically linking against it, plus the
runtime plugin registry under ``pxr/pluginfo/``.

The distribution name defaults to ``grill-usd-core`` (the unofficial testing
package for the wasm build — distinct from Pixar's official ``usd-core``, which
has no wasm wheels). Pass ``--dist-name usd-core`` for local parity testing;
the import name is ``pxr`` either way.

Layout mirrors the native PyPI relocation (build_scripts/pypi/package_files/
setup.py) adapted for a single monolithic Emscripten side module.

Usage:
  # Build + install first, then package from that install tree:
  python build_scripts/pyodide/build_spike.py --skip-onetbb --build-target install
  python build_scripts/pyodide/package_wheel.py \
      --build-root build/pyodide-spike \
      --output-dir dist/pyodide
"""
from __future__ import annotations

import argparse
import pathlib
import re
import shutil
import subprocess
import sys

from auditwheel_emscripten.module import parse_dylink_section, patch_runtime_path


SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent

# Bootstrap appended to the installed top-level pxr/__init__.py so Plug finds the
# vendored plugin registry. Pyodide loads every extension .so (and thus
# libusd_ms.so) at wheel-install time, before this module runs, so Plug's search
# path is already fixed and PXR_PLUGINPATH_NAME would be read too late; register
# pxr/pluginfo/ with the live registry instead.
PLUGIN_PATH_BOOTSTRAP = '''

# --- Pyodide: register the vendored plugin registry ------------------------
import os as _os
from pxr import Plug as _Plug
_Plug.Registry().RegisterPlugins(
    _os.path.join(_os.path.dirname(_os.path.realpath(__file__)), "pluginfo")
)
del _os, _Plug
# --------------------------------------------------------------------------
'''


SETUP_PY_TEMPLATE = '''\
import glob
import os

import setuptools
from wheel.bdist_wheel import bdist_wheel


class EmscriptenBdistWheel(bdist_wheel):
    def get_tag(self):
        return ("cp314", "cp314", "pyemscripten_2026_0_wasm32")


PYTHON_LIB_DIR = "lib/python"
PXR_DIR = os.path.join(PYTHON_LIB_DIR, "pxr")
PLUGINFO_DIR = os.path.join(PXR_DIR, "pluginfo")

# Ship every file under pxr/pluginfo/ (plugInfo.json, generatedSchema.usda,
# schema.usda, shaders/*, ...) as package data, referenced relative to pxr/.
pluginfo_files = [
    os.path.relpath(f, PXR_DIR)
    for f in glob.glob(os.path.join(PLUGINFO_DIR, "**", "*"), recursive=True)
    if os.path.isfile(f)
]

with open("README.md", encoding="utf-8") as fh:
    long_description = fh.read()

setuptools.setup(
    name="@DIST_NAME@",
    version="@VERSION@",
    description=(
        "Unofficial, experimental WebAssembly (Pyodide 314 / wasm32) build "
        "of Pixar's Universal Scene Description (usd-core module set)"
    ),
    long_description=long_description,
    long_description_content_type="text/markdown",
    # OpenUSD's terms (Tomorrow Open Source Technology License 1.0), matching
    # the official usd-core metadata; LICENSE.txt ships in the dist-info.
    license="LicenseRef-TOST-1.0",
    license_files=["LICENSE.txt"],
    author="Christian López Barrón (unofficial wasm build of Pixar's OpenUSD)",
    author_email="chris.gfz@gmail.com",
    url="https://github.com/chrizzFTD/OpenUSD",
    project_urls={
        "Source": "https://github.com/chrizzFTD/OpenUSD",
        "Build scripts": (
            "https://github.com/chrizzFTD/OpenUSD/tree/release/build_scripts/pyodide"
        ),
        "Roadmap": (
            "https://github.com/chrizzFTD/OpenUSD/blob/release/docs/pyodide/PLAN.md"
        ),
        "Browser demo": (
            "https://github.com/chrizzFTD/OpenUSD/tree/release/extras/pyodide/demo"
        ),
        "OpenUSD (upstream)": "https://openusd.org",
    },
    classifiers=[
        "Development Status :: 3 - Alpha",
        "Environment :: WebAssembly :: Emscripten",
        "Intended Audience :: Developers",
        "Programming Language :: Python :: 3.14",
        "Topic :: Multimedia :: Graphics :: 3D Modeling",
    ],
    packages=setuptools.find_packages(PYTHON_LIB_DIR),
    package_dir={"": PYTHON_LIB_DIR},
    # package_data is authoritative here: the staging tree is not a VCS
    # checkout, so include_package_data has nothing to discover. Pure-Python
    # companions (usdGenSchema.py, UsdUtils/*.py, ...) are picked up as normal
    # modules of their packages; we only need to declare the non-.py data.
    package_data={
        # Extension modules (in every package) + the vendored plugin registry.
        "": ["*.so"],
        "pxr": pluginfo_files,
    },
    cmdclass={"bdist_wheel": EmscriptenBdistWheel},
    zip_safe=False,
    python_requires=">=3.14, <3.15",
)
'''


def run(cmd: list[str], *, cwd: pathlib.Path | None = None) -> None:
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], cwd=cwd, check=True)


def find_wasm_opt() -> pathlib.Path | None:
    """Locate Binaryen's wasm-opt (PATH first, then the pyodide emsdk)."""
    found = shutil.which("wasm-opt")
    if found:
        return pathlib.Path(found)
    try:
        emsdk_dir = subprocess.run(
            ["pyodide", "config", "get", "emsdk_dir"],
            check=True, capture_output=True, text=True,
        ).stdout.strip().strip('"')
    except subprocess.CalledProcessError:
        return None
    candidate = pathlib.Path(emsdk_dir) / "upstream" / "bin" / "wasm-opt"
    return candidate if candidate.is_file() else None


def wasm_opt_monolith(
    monolith: pathlib.Path, out_dir: pathlib.Path, wasm_opt: pathlib.Path
) -> pathlib.Path:
    """Post-link size pass over libusd_ms.so.

    Runs wasm-opt -Oz + strip passes on a *copy* of the monolith (the inst/
    tree stays pristine) and returns the optimized file. Binaryen preserves
    the dylink.0 section that Pyodide's loader needs; behavior changes are
    gated by the Node + pyodide venv smoke tests.
    """
    out_dir.mkdir(parents=True, exist_ok=True)
    optimized = out_dir / monolith.name
    run([
        wasm_opt, "-Oz",
        "--strip-debug", "--strip-producers",
        "--all-features",
        monolith, "-o", optimized,
    ])
    before = monolith.stat().st_size
    after = optimized.stat().st_size
    print(
        f"wasm-opt {monolith.name}: {before:,} -> {after:,} bytes "
        f"({100.0 * (before - after) / before:.1f}% smaller)"
    )
    return optimized


def detect_version(
    inst: pathlib.Path, override: str | None, post: int | None = None
) -> str:
    """USD version from pxr.h, optionally with a PEP 440 .postN segment.

    ``--version`` (override) wins outright (for .devN / aN TestPyPI builds);
    ``--post N`` appends .postN for re-publishes of the same USD version
    (PyPI files are immutable, so every re-upload needs a new version).
    """
    if override:
        return override
    header = inst / "include" / "pxr" / "pxr.h"
    minor = patch = None
    if header.is_file():
        for line in header.read_text().splitlines():
            m = re.match(r"#define PXR_MINOR_VERSION (\d+)", line)
            if m:
                minor = m.group(1)
            m = re.match(r"#define PXR_PATCH_VERSION (\d+)", line)
            if m:
                patch = m.group(1)
    if minor is None or patch is None:
        raise RuntimeError(
            f"Could not read PXR_MINOR_VERSION / PXR_PATCH_VERSION from {header}. "
            "Pass --version explicitly, or run build_spike.py --build-target install first."
        )
    version = f"{minor}.{patch}"
    if post is not None:
        version += f".post{post}"
    return version


def stage_wheel(
    *, inst: pathlib.Path, stage_dir: pathlib.Path, version: str, dist_name: str
) -> tuple[pathlib.Path, pathlib.Path]:
    """Assemble the wheel staging tree from the USD install directory."""
    pxr_src = inst / "lib" / "python" / "pxr"
    if not (pxr_src / "__init__.py").is_file():
        raise FileNotFoundError(
            f"Missing {pxr_src}/__init__.py. Run build_spike.py "
            "--build-target install first."
        )
    monolith = inst / "lib" / "libusd_ms.so"
    if not monolith.is_file():
        raise FileNotFoundError(
            f"Missing shared monolith {monolith}. The Pyodide build must "
            "produce libusd_ms.so (-sSIDE_MODULE=1)."
        )

    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    lib_python = stage_dir / "lib" / "python"
    lib_python.mkdir(parents=True)
    pxr_dst = lib_python / "pxr"

    # 1. Copy the whole pxr Python package (extensions + pure-Python companions).
    shutil.copytree(pxr_src, pxr_dst)

    # 2. Relocate the plugin registry into pxr/pluginfo/. inst/lib/usd holds the
    #    aggregator + per-library resources; inst/plugin/usd/* holds C++ plugin
    #    resources (e.g. usdShaders). This breaks the native relative paths, but
    #    LibraryPath is empty for the monolithic core so there is no dlopen and
    #    the runtime plugin path (pxr/__init__.py bootstrap) fixes discovery.
    pluginfo_dst = pxr_dst / "pluginfo"
    lib_usd = inst / "lib" / "usd"
    if lib_usd.is_dir():
        shutil.copytree(lib_usd, pluginfo_dst)
    else:
        pluginfo_dst.mkdir(parents=True)
    plugin_usd = inst / "plugin" / "usd"
    if plugin_usd.is_dir():
        for child in plugin_usd.iterdir():
            dest = pluginfo_dst / child.name
            if child.is_dir():
                shutil.copytree(child, dest, dirs_exist_ok=True)
            else:
                shutil.copy2(child, dest)

    # 3. Append the runtime plugin-path bootstrap to the top-level __init__.py.
    init_py = pxr_dst / "__init__.py"
    init_py.write_text(init_py.read_text() + PLUGIN_PATH_BOOTSTRAP)

    # 4. Stage the PyPI long_description README and the OpenUSD license.
    shutil.copy2(SCRIPT_DIR / "pypi_readme.md", stage_dir / "README.md")
    shutil.copy2(REPO_ROOT / "LICENSE.txt", stage_dir / "LICENSE.txt")

    # 5. Emit setup.py.
    (stage_dir / "setup.py").write_text(
        SETUP_PY_TEMPLATE
        .replace("@DIST_NAME@", dist_name)
        .replace("@VERSION@", version)
    )

    return monolith, stage_dir


def check_dylink_reencodable(module: pathlib.Path) -> None:
    """Refuse modules that auditwheel-emscripten's dylink.0 encoder corrupts.

    ``patch_runtime_path`` re-encodes the whole dylink.0 section and writes the
    IMPORT_INFO entry count as the number of import *modules*, so any module
    with more IMPORT_INFO entries than modules (libusd_ms.so has 7 in "env")
    would be silently corrupted. Today's extensions are safe; fail loudly if
    that changes instead of shipping a broken wheel.
    """
    import_info = parse_dylink_section(module).import_info
    entries = sum(len(fields) for fields in import_info.values())
    if entries != len(import_info):
        raise RuntimeError(
            f"{module.name}: dylink.0 IMPORT_INFO has {entries} entries across "
            f"{len(import_info)} modules; patch_runtime_path would corrupt it"
        )


def build_and_vendor(
    *, stage_dir: pathlib.Path, monolith: pathlib.Path, output_dir: pathlib.Path
) -> pathlib.Path:
    """Build the wheel and vendor libusd_ms.so into ``<dist>.libs/``.

    Each pxr ``*.so`` extension NEEDs libusd_ms.so, which Pyodide's loader finds
    through the extension's dylink.0 RUNTIME_PATH, so only the extensions get
    an ``$ORIGIN``-relative RUNTIME_PATH. libusd_ms.so has no NEEDED entries
    and is vendored byte-for-byte: re-encoding its dylink.0 section with
    auditwheel-emscripten (as ``pyodide auditwheel repair`` does, through
    0.3.0) corrupts the IMPORT_INFO subsection (the entry count is written as
    the number of import modules).
    """
    run([sys.executable, "setup.py", "bdist_wheel"], cwd=stage_dir)
    wheels = list((stage_dir / "dist").glob("*.whl"))
    if len(wheels) != 1:
        raise RuntimeError(f"expected one bdist_wheel output, got {wheels}")
    wheel = wheels[0]

    unpack_root = stage_dir / "unpacked"
    run([sys.executable, "-m", "wheel", "unpack", wheel, "--dest", unpack_root])
    (unpacked,) = unpack_root.iterdir()

    libs_dir = unpacked / (wheel.name.split("-")[0] + ".libs")
    libs_dir.mkdir()
    shutil.copy2(monolith, libs_dir / "libusd_ms.so")
    for extension in (unpacked / "pxr").glob("**/*.so"):
        check_dylink_reencodable(extension)
        extension.write_bytes(patch_runtime_path(extension, libs_dir))

    output_dir.mkdir(parents=True, exist_ok=True)
    run([sys.executable, "-m", "wheel", "pack", unpacked, "--dest-dir", output_dir])
    return output_dir / wheel.name


def twine_check(wheel: pathlib.Path) -> None:
    """Validate the wheel's PyPI metadata; fail packaging on error."""
    run([sys.executable, "-m", "twine", "check", "--strict", str(wheel)])


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Package the grill-usd-core Pyodide wheel"
    )
    parser.add_argument(
        "--dist-name",
        default="grill-usd-core",
        help="distribution (PyPI) name; drives the wheel filename and the "
             "vendored <name>.libs/ directory. Use 'usd-core' for local "
             "parity testing. The import name is always 'pxr'.",
    )
    parser.add_argument(
        "--build-root",
        type=pathlib.Path,
        default=REPO_ROOT / "build" / "pyodide-spike",
        help="build_spike.py working directory (contains inst/)",
    )
    parser.add_argument(
        "--inst",
        type=pathlib.Path,
        default=None,
        help="USD install prefix (default: <build-root>/inst)",
    )
    parser.add_argument(
        "--output-dir",
        type=pathlib.Path,
        default=REPO_ROOT / "dist" / "pyodide",
        help="directory for the wheel output",
    )
    parser.add_argument(
        "--version",
        default=None,
        help="wheel version override (e.g. 26.11.dev1 for TestPyPI iteration)",
    )
    parser.add_argument(
        "--post",
        type=int,
        default=None,
        help="append a PEP 440 .postN segment to the pxr.h-derived version "
             "(re-publish of the same USD version; ignored with --version)",
    )
    parser.add_argument(
        "--skip-twine-check",
        action="store_true",
        help="skip the twine check metadata validation of the built wheel",
    )
    parser.add_argument(
        "--no-wasm-opt",
        action="store_true",
        help="skip the wasm-opt -Oz/strip size pass over libusd_ms.so",
    )
    parser.add_argument(
        "--stage-dir",
        type=pathlib.Path,
        default=None,
        help="staging tree (default: <build-root>/wheel-stage)",
    )
    args = parser.parse_args()

    if shutil.which("pyodide") is None:
        print("ERROR: pyodide CLI not found (pip install pyodide-build)", file=sys.stderr)
        sys.exit(1)

    inst = args.inst or (args.build_root / "inst")
    version = detect_version(inst, args.version, args.post)
    stage_dir = args.stage_dir or (args.build_root / "wheel-stage")

    monolith, stage_dir = stage_wheel(
        inst=inst, stage_dir=stage_dir, version=version, dist_name=args.dist_name
    )
    if not args.no_wasm_opt:
        wasm_opt = find_wasm_opt()
        if wasm_opt is None:
            print(
                "ERROR: wasm-opt not found (PATH or pyodide emsdk); "
                "pass --no-wasm-opt to skip the size pass",
                file=sys.stderr,
            )
            sys.exit(1)
        monolith = wasm_opt_monolith(monolith, stage_dir / "libs-opt", wasm_opt)
    wheel = build_and_vendor(
        stage_dir=stage_dir, monolith=monolith, output_dir=args.output_dir
    )
    if not args.skip_twine_check:
        twine_check(wheel)
    print(f"\nBuilt {args.dist_name} wheel: {wheel} "
          f"({wheel.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
