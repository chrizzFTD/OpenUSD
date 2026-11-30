# CLAUDE.md

Fork of OpenUSD. Current focus: the **Pyodide/WASM `usd-core` wheel published as
`grill-usd-core`** (Pyodide 314 / Emscripten 5.0.3). Status and design are in
`docs/pyodide/PLAN.md`, and the code is in `build_scripts/pyodide/` and
`extras/pyodide/`. `AGENTS.md` holds the equivalent notes for Cursor Cloud.
The native C++ build and ctest are out of scope; don't use them to check Pyodide
changes.

## Pyodide build & test (Claude cloud env "OpenUSD")

The environment's setup script preinstalls `/opt/pyodide-venv`: host Python 3.14,
`pyodide-build==0.39.4` (the CI pin), `setuptools`, `twine`, xbuildenv 314.0.2
(Python 3.14.2, ABI 2026_0) and Emscripten 5.0.3. Measured on 4 cores with a fresh
build dir: build about 15 min, package about 20 s, smoke tests about 30 s.

```bash
export PATH=/opt/pyodide-venv/bin:$PATH NODE_USE_ENV_PROXY=1
pyodide config list | grep -E 'python_version|emscripten_version'  # expect 3.14.2 / 5.0.3

# GitHub /archive/ tarballs return 403 here, so pre-clone oneTBB (build_spike.py skips its download if this exists):
[ -d build/pyodide-spike/downloads/oneTBB-2021.12.0 ] || git clone --depth 1 --branch v2021.12.0 \
  https://github.com/oneapi-src/oneTBB build/pyodide-spike/downloads/oneTBB-2021.12.0

python build_scripts/pyodide/build_spike.py --configure-only          # ~30 s sanity check
python build_scripts/pyodide/build_spike.py --build-target install    # ~15 min cold: run in background
#   add --skip-onetbb on rebuilds to reuse build/pyodide-spike/tbb
python build_scripts/pyodide/package_wheel.py --dist-name grill-usd-core   # -> dist/pyodide/*.whl (~12 MB)
(cd build_scripts/pyodide && npm ci && node test_usd_import.mjs ../../dist/pyodide/*.whl)
bash build_scripts/pyodide/test_pyodide_venv.sh dist/pyodide/*.whl
```

Gotchas:
- `NODE_USE_ENV_PROXY=1` is required: Node's built-in fetch ignores the HTTPS proxy,
  so `loadPackage("micropip")` from `cdn.jsdelivr.net` fails ("fetch failed") without it.
- Don't run `pyodide auditwheel repair` on the wheel. It re-encodes `libusd_ms.so`'s
  dylink.0 section and corrupts IMPORT_INFO (auditwheel-emscripten through 0.3.0).
  `package_wheel.py` vendors the monolith byte-for-byte and patches RUNTIME_PATH only
  on the `_*.so` extensions. That RUNTIME_PATH is required for the loader to find
  `libusd_ms.so`.
- Plugins are found only through `Plug.Registry().RegisterPlugins(pxr/pluginfo)` in the
  wheel's `pxr/__init__.py` bootstrap. `PXR_PLUGINPATH_NAME` is read at library load
  (wheel-install time, before the bootstrap), and `dladdr` gives no library path under
  Emscripten. To debug discovery, pass
  `loadPyodide({ env: { TF_DEBUG: "PLUG_INFO_SEARCH" } })`.
- Don't source `emsdk_env.sh` yourself: `build_spike.py` finds and sources it.
- The configure-time warning that `jinja2` is missing is expected (it probes the cross
  interpreter).
- Network: public `git clone` and GitHub release assets work. GitHub `/archive/`
  tarballs do not. `pyodide.github.io` and `cdn.jsdelivr.net` are allowed.
- Only `build/pyodide-spike/` and `dist/` hold build state (gitignored). A fresh
  container rebuilds everything.
