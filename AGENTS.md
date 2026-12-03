# Guidelines

## Comments

- Comment only when it adds something the code doesn't already say — explain *why*, not *what*. Skip comments that just restate the next line.
- When a comment is needed, keep it to a single line and concise. Do not write multi-line comment blocks of prose.
- The single-line rule does not apply to structural section banners (`// ===`/title/`// ===`) or to license/file headers.

## Callbacks

- Prefer C-style callbacks: a plain function pointer, plus a `void*` context argument where the callback needs state. Prefer them to `std::function`, `std::future` and capturing lambdas in APIs that other code calls.
- State in the header which thread a callback runs on, and whether it may throw. Allow `nullptr` for an optional callback, and document it.

## Building

Build with `scripts/build.py`, not the CMake presets directly. Run `bash bootstrap.sh` (Linux) or `bootstrap.bat` (Windows)
once per checkout, to install the toolchain and configure the presets:

- `python3 scripts/build.py [--preset debug|relwithdebinfo|release] [--platform windows|linux|all]` (on Windows, `python scripts\build.py`).
- Pick the platform by what changed:
  - `windows`: changes under `backend/platform/windows` or other Windows-only code.
  - `linux`: changes under `backend/platform/linux` or other Linux-only code.
  - both (the default on Linux): changes to shared code (`backend/src`, `backend/include`, `backend/CMakeLists.txt`, `backend/cmake`, `assets`), or before handing work off.
- Each build rebuilds `frontend/dist` and writes its results to `bin/<Configuration>/`. Don't build `frontend` by hand for a build.
- Don't commit `bin/`, `frontend/dist`, `build/` or `.toolchain/` output.
- When a change needs a rebuild to take effect and GW Launcher is running, stop the running instance, rebuild, then launch the rebuilt `bin/` executable again.
