# CLAUDE.md

Fork of Pixar's OpenUSD (`chrizzFTD/OpenUSD`). Upstream code lives under `pxr/`
(`base`, `usd`, `exec`, `imaging`, `usdImaging`, `usdValidation`); CMake helpers in
`cmake/` (`cmake/macros/Public.cmake`: `pxr_library`, `pxr_build_test`,
`pxr_register_test`); dependency builder in `build_scripts/build_usd.py`.

## Branches

- `release` / `dev` track upstream (`release` here may lag upstream; `v26.11` is the
  26.11.1 sync). Fast-forward `dev` from upstream when starting new work.
- Active fork work: a **Pyodide/WASM `usd-core` wheel published as `grill-usd-core`**,
  stacked on `cursor/pyodide-*` branches (PRs #1, #2, #4, #5, #6, #8). Newest:
  `cursor/pyodide-usd-core-26.11-e0c7`. Status and design: `docs/pyodide/PLAN.md`;
  toolchain notes: `AGENTS.md` on those branches.
- Upstream PRs target `dev` and use `.github/pull_request_template.md`.

## Full build with imaging and usdview (`grill` cloud environment)

Used to change OpenUSD and [thegrill/grill](https://github.com/thegrill/grill) together.
When a session has both repos, the `grill` environment's setup script creates
`/opt/usd-dev` from `grill/environment-usd-dev.yml`: Python 3.15 and OpenUSD's
dependencies from conda-forge (oneTBB, OpenSubdiv 3.7, MaterialX, PySide6, PyOpenGL,
glfw, jinja2), plus cmake < 4, ninja, ccache and gdb. It holds no `openusd`: build it
**on request**, into that same prefix, so `pxr`, `usdview` and the tools work with no
`PYTHONPATH` changes. Nothing survives the session: a new session builds from scratch.

```bash
export PATH=/opt/usd-dev/bin:$PATH USD_BUILD=/home/user/usd-build
export CCACHE_DIR=/home/user/.ccache-usd CCACHE_BASEDIR=/home/user CCACHE_COMPILERCHECK=content CCACHE_NOHASHDIR=1
git fetch --depth 300 https://github.com/PixarAnimationStudios/OpenUSD dev   # sessions clone `release`
cmake -S /home/user/OpenUSD -B $USD_BUILD -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_INSTALL_PREFIX=/opt/usd-dev -DCMAKE_PREFIX_PATH=/opt/usd-dev \
  -DPython3_EXECUTABLE=/opt/usd-dev/bin/python -DCMAKE_EXE_LINKER_FLAGS=-Wl,--no-as-needed \
  -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DCMAKE_C_COMPILER_LAUNCHER=ccache \
  -DPXR_ENABLE_MATERIALX_SUPPORT=ON -DPXR_BUILD_TUTORIALS=OFF -DPXR_BUILD_TESTS=ON
ninja -C $USD_BUILD install                       # about 45 min cold on 4 cores, 13 GB build tree
python -m pip install --no-deps -e /home/user/grill && (cd /home/user/grill && python -m pytest)
cd $USD_BUILD && xvfb-run -a -s "-screen 0 1920x1080x24" \
  ctest -j4 --timeout 900 --output-on-failure -E "testWorkThreadLimitsDefault|_Perf_" -LE flaky
```

- Compiler is the system gcc 13. Conda's libraries need at most GLIBCXX 3.4.29, so this works.
- `-Wl,--no-as-needed` is required for conda's Python 3.14, which links libpython
  statically: `PXR_PY_UNDEFINED_DYNAMIC_LOOKUP` turns on, libraries leave Python symbols
  undefined, and Ubuntu's gcc passes `--as-needed`, which drops `libpython` from test
  executables (`undefined reference to PyTuple_GetItem`, first seen on `testJsIO`).
  conda's Python 3.15 ships `libpython3.15.so`, so libraries link it directly; the
  flag is harmless there.
- Switching Python versions needs a fresh build tree. ccache still helps less than
  expected (24% hits from 3.14 to 3.15): most sources include Python headers indirectly.
- Don't set `QT_QPA_PLATFORM=offscreen` for ctest: Qt then prints "This plugin does not
  support propagateSizeHints()", which breaks the `testUsdviewFileArguments*` baselines,
  and `testUsdAppUtilsFrameRecorder` finds no renderer plugin. Xvfb is enough.
- Build type is RelWithDebInfo (`-O2 -g`, debuggable with `gdb`; some locals show as
  optimized out). For `-O0` everywhere, configure with `-DCMAKE_BUILD_TYPE=Debug`
  (much slower usdview on large scenes such as ALab).
- GL tests run on Mesa llvmpipe (OpenGL 4.5 core) under Xvfb. They need the
  `GLX_SAMPLES` fix in `garch/glPlatformDebugWindowGLX.cpp` (commit "Don't request
  GLX_SAMPLES=1 ..."): without it all ~600 GL tests abort on `glXChooseFBConfig failed`.
- Baseline (dev `114ff24e4`, Python 3.15.3): 1803/1830 pass, about 15 min; Python 3.14
  showed the same failures. Expected failures:
  - Running as root (`chmod a-w` does not stop root): `TfFileUtils`,
    `TfAtomicOfstreamWrapper`, `TfSafeOutputFile`, `testUsdUtilsStitchClips`,
    `testUsdEditFilePermissions1`.
  - llvmpipe has no bindless buffers: 9 `testHdStCodeGen_GL_*` (baselines expect them).
  - MaterialX 1.39.6 here vs 1.39.4 in the baselines (conda-forge has no 1.39.4):
    9 `testHdStMaterialXShaderGen_*`.
  - llvmpipe limits and precision: `testHdStInstancing_Div5_Level2` (18/16 storage
    blocks), `testHdxPresentTask`, `testHdxPickResolveMode`,
    `testUsdImagingGLPickAndHighlight_SceneIndex`.
- grill's 33 tests pass against this build, and usdview renders ALab
  (`/opt/grill-assets/ALab/ALab/entry.usda`, camera
  `/root/camera01/GEO/renderCam_hrc/renderCam_buffer/renderCam_srt/renderCam`).
- Python 3.15 needed no source changes on this `dev`. A newer Python version needs
  conda-forge builds of PySide6 and numpy for it: check with
  `micromamba create --dry-run` before changing the env file.

## Core build in the "OpenUSD" cloud environment (Pyodide work)

That environment's setup script preinstalls `libtbb-dev`, `ccache`, `ninja`, `jinja2`, `uv`,
Python 3.14 and a Pyodide venv at `/opt/pyodide-venv` (pyodide-build, xbuildenv 314.0.2,
Emscripten 5.0.3). Machine: 4 cores, 15 GB RAM.

Network gotchas (both environments):
- `git clone` of any public GitHub repo works, and so do release assets
  (`/releases/download/...`). **`github.com/<owner>/<repo>/archive/...` tarballs
  return 403**, so `build_usd.py` cannot fetch its dependencies here. Instead, use
  conda-forge or apt packages, or `git clone --depth 1 --branch <tag>`.
- `archives.boost.io` is not allowed. The GitHub API refuses fork syncs
  (`merge-upstream`): fast-forward with `git push origin <sha>:refs/heads/dev` instead.

Core USD without imaging, about 35 min cold:

```bash
cmake -S . -B /home/user/usd-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/home/user/usd-install -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DPXR_BUILD_IMAGING=OFF -DPXR_BUILD_USD_IMAGING=OFF -DPXR_BUILD_EXAMPLES=OFF \
  -DPXR_BUILD_TUTORIALS=OFF -DPXR_BUILD_TESTS=ON -DPython3_EXECUTABLE=/usr/local/bin/python3
ninja -C /home/user/usd-build install
cd /home/user/usd-build && ctest -j4 --output-on-failure -E "testWorkThreadLimitsDefault|_Perf_" -LE flaky
```

Baseline there: 966/971 pass; the 5 root-permission tests above fail.

## Working on the build (both)

- Tests run against the **install** tree: always `ninja install` before `ctest`.
- `ctest -R <name>` for a focused run; `ninja -C $USD_BUILD <lib>` builds one library
  (e.g. `sdf`, `usd`, `garch`).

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
