# CLAUDE.md

Fork of Pixar's OpenUSD (`chrizzFTD/OpenUSD`). Upstream code lives under `pxr/`
(`base`, `usd`, `exec`, `imaging`, `usdImaging`, `usdValidation`); CMake helpers in
`cmake/` (`cmake/macros/Public.cmake`: `pxr_library`, `pxr_build_test`,
`pxr_register_test`); dependency builder in `build_scripts/build_usd.py`.

## Branches

- `release` / `dev` track upstream (`release` here may lag upstream; `v26.11` is the
  26.11.1 sync).
- Active fork work: a **Pyodide/WASM `usd-core` wheel published as `grill-usd-core`**,
  stacked on `cursor/pyodide-*` branches (PRs #1, #2, #4, #5, #6, #8). Newest:
  `cursor/pyodide-usd-core-26.11-e0c7`. Status and design: `docs/pyodide/PLAN.md`;
  toolchain notes: `AGENTS.md` on those branches.
- Upstream PRs target `dev` and use `.github/pull_request_template.md`.

## Claude cloud environment ("OpenUSD")

The setup script preinstalls `libtbb-dev`, `ccache`, `ninja`, `jinja2`, `uv`, Python 3.14
and a Pyodide venv at `/opt/pyodide-venv` (pyodide-build, xbuildenv 314.0.2,
Emscripten 5.0.3). Machine: 4 cores, 15 GB RAM.

Network gotchas:
- `git clone` of any public GitHub repo works, and so do release assets
  (`/releases/download/...`). **`github.com/<owner>/<repo>/archive/...` tarballs
  return 403**, so `build_usd.py` cannot fetch its dependencies here. Instead, use apt
  packages or `git clone --depth 1 --branch <tag>`.
- `archives.boost.io`, `sourceforge.net` and `gitlab.com` are not allowed.
  `pyodide.github.io` and `cdn.jsdelivr.net` are allowed.

## Native build (core USD, no imaging): about 35 min cold on 4 cores

```bash
cmake -S . -B /home/user/usd-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/home/user/usd-install -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DPXR_BUILD_IMAGING=OFF -DPXR_BUILD_USD_IMAGING=OFF -DPXR_BUILD_EXAMPLES=OFF \
  -DPXR_BUILD_TUTORIALS=OFF -DPXR_BUILD_TESTS=ON -DPython3_EXECUTABLE=/usr/local/bin/python3
ninja -C /home/user/usd-build install      # tests run against the INSTALL tree: always install first
cd /home/user/usd-build && ctest -j4 --output-on-failure -E "testWorkThreadLimitsDefault|_Perf_" -LE flaky
```

- Use `ctest -R <name>` for a focused run after an incremental `ninja install`.
  Build a single library with `ninja -C /home/user/usd-build <lib>` (e.g. `sdf`, `usd`).
- Baseline: 966/971 pass. These fail only because the container runs as root
  (permission checks): `TfFileUtils`, `TfAtomicOfstreamWrapper`, `TfSafeOutputFile`,
  `testUsdUtilsStitchClips`, `testUsdEditFilePermissions1`. Ignore them.
- Imaging/usdview: build against conda-forge dependencies instead of apt (see the
  `usd-dev` environment, `environment-usd-dev.yml` in thegrill/grill). Notes in progress.

## Pyodide build (on a `cursor/pyodide-*` branch)

```bash
export PATH=/opt/pyodide-venv/bin:$PATH
# build_spike.py downloads oneTBB as a GitHub archive (blocked); pre-clone it instead:
mkdir -p build/pyodide-spike/downloads
git clone --depth 1 --branch v2021.12.0 https://github.com/oneapi-src/oneTBB \
  build/pyodide-spike/downloads/oneTBB-2021.12.0
python3.14 build_scripts/pyodide/build_spike.py --configure-only          # ~30 s, verified
python3.14 build_scripts/pyodide/build_spike.py --skip-onetbb --build-target install
python3.14 build_scripts/pyodide/package_wheel.py --dist-name grill-usd-core
cd build_scripts/pyodide && npm install && node test_usd_import.mjs <wheel>
```

## Conventions

- Follow the upstream coding guidelines (4-space indent, 80 columns, `Pxr`/`Tf`-style
  naming, Apache-2.0 header on new files) and add tests under the library's `testenv/`,
  registered in its `CMakeLists.txt`.
- Don't use the native build to verify Pyodide-only changes, or the reverse. Each has
  its own CMake mode (`PXR_BUILD_PYODIDE`).
