# AGENTS.md

## Cursor Cloud specific instructions

### Scope of this environment

This Cloud Agent environment is provisioned for the **OpenUSD Pyodide cross-build**
work (browser `usd-core` Python bindings via Pyodide 314 / Emscripten 5.0.3). The
Pyodide build code and docs live under `build_scripts/pyodide/`, `docs/pyodide/`,
and `extras/pyodide/` on the 26.11-based pyodide branches. Start from
`docs/pyodide/PLAN.md` for current status.

This scope does **not** include the full native (Linux) OpenUSD C++/CMake build or
its CTest suite — only the Pyodide/wasm cross-build toolchain.

### Toolchain (baked into the snapshot)

The following are pre-installed in the VM snapshot; the startup update script only
refreshes them and does not re-download the heavy pieces:

- `pyodide-build==0.39.4`, `jinja2`, `wheel` (host Python 3.12, pip user site `~/.local`).
- Pyodide cross-build environment `314.0.2` (`pyodide xbuildenv install 314.0.2`)
  → Python 3.14.2, ABI `2026_0`, cached under `~/.cache/pyodide-build/`.
- Emscripten SDK `5.0.3` (`pyodide xbuildenv install-emscripten`), also under
  `~/.cache/pyodide-build/`.
- Node `pyodide` package in `build_scripts/pyodide/node_modules` (for the smoke test).

`pyodide config list` should report `python_version="3.14.2"`,
`emscripten_version="5.0.3"`, `pyodide_abi_version="2026_0"`. If the active env is
not selected after a fresh VM, run `pyodide xbuildenv use 314.0.2` (no download).

### Non-obvious gotchas

- **PATH**: the `pyodide` CLI installs to `~/.local/bin`, which is added to PATH in
  `~/.bashrc`. Non-login/non-interactive shells may not source it — call
  `~/.local/bin/pyodide` directly or prepend `~/.local/bin` to PATH if `pyodide`
  is not found.
- **Do not manually source `emsdk_env.sh`** before running the build script:
  `build_scripts/pyodide/build_spike.py` discovers `emsdk_dir` via
  `pyodide config get` and sources `emsdk_env.sh` itself.
- **`jinja2` "missing dependency" warning at configure time is expected and
  harmless here**: `build_spike.py` points `Python3_EXECUTABLE` at the cross
  Pyodide interpreter, which is what CMake's `FindJinja2` probes — that interpreter
  has no `jinja2`. Host Python *does* have `jinja2`.
- **`pyodide venv` needs host CPython 3.14** (CI uses setup-python 3.14). The
  snapshot's host Python is 3.12, so the venv gate is CI-only unless 3.14 is
  installed locally.

### Build / test commands (Pyodide)

Run from the repo root (a pyodide branch that contains `build_scripts/pyodide/`):

- Validate the toolchain / CMake configure only:
  `python3 build_scripts/pyodide/build_spike.py --configure-only`
- Full install (shared `libusd_ms.so` + thin `_*.so` modules — long-running):
  `python3 build_scripts/pyodide/build_spike.py --skip-onetbb --build-target install`
- Package the wheel: `python3 build_scripts/pyodide/package_wheel.py --dist-name grill-usd-core`
- Node smoke test (no browser):
  `cd build_scripts/pyodide && npm ci && node test_usd_import.mjs <path-to-wheel>`
- Optional `pyodide venv` smoke test (needs host CPython 3.14):
  `bash build_scripts/pyodide/test_pyodide_venv.sh <path-to-wheel>`
