# OpenUSD Pyodide Python Bindings

**Repository:** [chrizzFTD/OpenUSD](https://github.com/chrizzFTD/OpenUSD) (fork only; do not upstream to Pixar)

**Goal:** Ship a `usd-core`-equivalent `pyemscripten_2026_0_wasm32` wheel (`grill-usd-core`) for interactive USD scripting in the browser via [pyrepl-web `grill`](https://github.com/chrizzFTD/pyrepl-web/tree/grill) (Pyodide 314).

## Status (26.11)

- **Base:** upstream OpenUSD **`v26.11.1`** → wheel version **`26.11`** from `pxr.h`.
- **Layout:** shared `libusd_ms.so` (`SIDE_MODULE=1`) + thin `_*.so` (`SIDE_MODULE=2`) + `pxr/pluginfo` + `RegisterPlugins` bootstrap; dist name `grill-usd-core`, import `pxr`.
- **On PyPI today:** [`grill-usd-core==26.11`](https://pypi.org/project/grill-usd-core/26.11/)
  (plus the earlier [`26.8`](https://pypi.org/project/grill-usd-core/26.8/)).
  TestPyPI dry-run: [`26.11.dev1`](https://test.pypi.org/project/grill-usd-core/26.11.dev1/).
  Validated live: Node micropip install from the default index, `pyodide venv`
  pip install, author/serialize round-trip, and Sdr `UsdPreviewSurface`
  discovery.
- Historical A→B→C design notes were removed from this tree; this file is the source of truth.

## Architecture

Two Emscripten modes coexist:

| | MAIN_MODULE embed (`wasm` target) | `PXR_BUILD_PYODIDE=ON` |
|--|--|--|
| Libs | static monolith | shared `usd_ms` + Python extensions |
| EH | `-fexceptions` | `-fwasm-exceptions` + `SUPPORT_LONGJMP=wasm` |
| Toolchain | Emscripten 5.0.7 (OpenUSD CI) | Pyodide xbuildenv `314.0.2` (Emscripten 5.0.3) |
| Embed | `--embed-file` plugInfo/resources | no embed (wheel `pxr/pluginfo/` + `RegisterPlugins`) |

`PXR_BUILD_PYODIDE` forces `PXR_BUILD_MONOLITHIC` + `BUILD_SHARED_LIBS` and requires Emscripten + Python.

Wheel layout:

```
grill_usd_core-*.whl
├── pxr/           # extensions + RegisterPlugins bootstrap + pluginfo/
└── grill_usd_core.libs/libusd_ms.so
```

## Build / test / publish

```bash
pip install 'pyodide-build==0.39.4' jinja2 wheel setuptools twine
pyodide xbuildenv install 314.0.2 --force && pyodide xbuildenv use 314.0.2
pyodide xbuildenv install-emscripten

python build_scripts/pyodide/build_spike.py --build-target install \
    --build-root build/pyodide-spike
python build_scripts/pyodide/package_wheel.py \
    --build-root build/pyodide-spike --output-dir dist/pyodide

# Node harness (always)
cd build_scripts/pyodide && npm ci
node test_usd_import.mjs ../../dist/pyodide/grill_usd_core-*.whl

# Optional: needs host CPython 3.14
bash build_scripts/pyodide/test_pyodide_venv.sh dist/pyodide/grill_usd_core-*.whl
```

CI: `.github/workflows/pyodide-wheel.yml` (`workflow_dispatch`, or tag `pyodide-v*` for build+artifact only). Publish to TestPyPI/PyPI is **manual** via `workflow_dispatch` with `publish=testpypi|pypi` (OIDC Trusted Publishing).

## Browser demo

`extras/pyodide/demo/` defaults to a **local 26.11 wheel**. Copy the built wheel into that directory, build pyrepl-web `grill`, then:

```bash
python3 extras/pyodide/demo/server.py --pyrepl-dist ../pyrepl-web/dist
```

Canonical install path is now `packages="grill-usd-core"` (resolves `26.11`
from PyPI); keep a local `packages="./grill_usd_core-26.11-….whl"` line for
offline development.

## Constraints

| Topic | Decision |
|-------|----------|
| Scope | Match `usd-core` (no imaging) |
| Dist name | `grill-usd-core` (unofficial); import stays `pxr` |
| No pthread | pyemscripten SIDE_MODULE ABI |
| Size | `Release` compile + packager `wasm-opt -Oz` on a copy of `libusd_ms.so` |
