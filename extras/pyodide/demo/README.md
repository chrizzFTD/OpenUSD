# OpenUSD Pyodide browser demo

Interactive browser demo for the local **`grill-usd-core` 26.11** wheel using
**[pyrepl-web `grill`](https://github.com/chrizzFTD/pyrepl-web/tree/grill)** as
the REPL runtime. No changes to pyrepl-web — only consume its built `pyrepl.js`.

Until `26.11` is published, `index.html` defaults to a **local wheel** in this
directory (not PyPI `26.8`).

## Prerequisites

1. **Build pyrepl-web `grill`** (sibling clone):

   ```bash
   git clone -b grill https://github.com/chrizzFTD/pyrepl-web.git ../pyrepl-web
   cd ../pyrepl-web && bun install && bun run build
   ```

2. **Build + package the 26.11 wheel** and copy it here:

   ```bash
   pip install 'pyodide-build==0.39.4' jinja2 wheel setuptools twine
   pyodide xbuildenv install 314.0.2 --force && pyodide xbuildenv use 314.0.2
   pyodide xbuildenv install-emscripten
   python build_scripts/pyodide/build_spike.py --build-target install \
       --build-root build/pyodide-spike
   python build_scripts/pyodide/package_wheel.py \
       --build-root build/pyodide-spike \
       --output-dir dist/pyodide
   cp dist/pyodide/grill_usd_core-26.11-cp314-cp314-pyemscripten_2026_0_wasm32.whl \
       extras/pyodide/demo/
   ```

   (Use `--skip-onetbb` after the first successful oneTBB build.)

## Serve the demo

```bash
python3 extras/pyodide/demo/server.py \
    --pyrepl-dist ../pyrepl-web/dist   # adjust to your clone
```

Open `http://localhost:8765/index.html`.

After `grill-usd-core==26.11` is on PyPI, you may set
`packages="grill-usd-core"` in `index.html` instead of the local path.

## Automated smoke tests (no browser)

```bash
cd build_scripts/pyodide && npm ci
node test_usd_import.mjs ../../dist/pyodide/grill_usd_core-*.whl

# Optional — needs host CPython 3.14
bash build_scripts/pyodide/test_pyodide_venv.sh \
    ../../dist/pyodide/grill_usd_core-*.whl
```
