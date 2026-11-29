# GW Launcher Development

The launcher is a C++ program in `backend/`, with a web page in `frontend/` that it shows in a native window. Windows and Linux builds come from the same sources. Built executables go to `bin/<Configuration>/`, which is not committed.

## Layout

| Folder | What's in it |
|---|---|
| `backend/src` | Shared launcher code: accounts, settings, launch steps, issues, the windows' bridge. |
| `backend/platform/windows`, `backend/platform/linux` | The platform layer: windows, desktop, launching the game, networking, tray, shortcuts. |
| `backend/include` | Headers for the shared code and the platform layer. |
| `backend/third_party` | Vendored code, each library with its own `LICENSE.txt`. The GTK and WebKitGTK headers are stubs, so the Linux build needs none of their development packages. |
| `backend/cmake` | Build helpers: the llvm-mingw toolchain file, and the page embedding. |
| `CMakePresets.json`, `CMakeLists.txt` | The presets (`windows-*` and `linux-*`, each in Debug, RelWithDebInfo and Release), and the root entry point the IDEs open. The project itself is in `backend/`. |
| `bootstrap/` | IDE settings (CLion, VS Code) that the bootstrap copies into the checkout. |
| `scripts` | The bootstrap, toolchain and build scripts (Python, shared by Linux and Windows). |
| `frontend` | The web page. `frontend/dist` is built from the sources and compiled in, so it's git-ignored. |
| `assets` | Icons and the stylesheet template, compiled in as well. |
| `bin/<Configuration>` | Build output. Ignored by git. |
| `build/<host>/<preset>` | CMake build folders, one per host and preset. Ignored by git. |
| `.toolchain` | The pinned llvm-mingw, and the header links on Linux. Ignored by git. |

## Setting up

Run the bootstrap once per checkout. It installs what the platform needs, provisions the toolchain, configures the presets and sets the IDE settings up. It opens and builds nothing:

- Linux: `bash bootstrap.sh`
- Windows: `bootstrap.bat`

Re-running it is quick, and each step is skipped when it's already done.

## Building

Build with `scripts/build.py`. It builds the page, then the launcher for the chosen configuration:

```
python3 scripts/build.py                          # relwithdebinfo: Windows and Linux (on Linux)
python3 scripts/build.py --preset release
python3 scripts/build.py --platform windows --preset debug
python3 scripts/build.py --clean                  # cleans the build folders
python3 scripts/build.py --rebuild --target gwlauncher
```

On Windows, use `python scripts\build.py`. The Linux launcher needs a Linux host, so on Windows `--platform windows` is the only option.

| Preset | Configuration | Windows output | Linux output |
|---|---|---|---|
| `debug` | Debug | `bin/Debug/GW_Launcher.exe`, `GW_Launcher.pdb` | `bin/Debug/GW_Launcher`, `GW_Launcher.debug`, `GW_Launcher.AppImage` |
| `relwithdebinfo` | RelWithDebInfo | `bin/RelWithDebInfo/...` | `bin/RelWithDebInfo/...` |
| `release` | Release | `bin/Release/...` | `bin/Release/...` |

The launcher's build number comes from the git history (the commit count), and each build is logged to `logs/`. Builds in the same folder take turns, so IDEs can build in parallel.

### Windows

The Windows launcher is cross-compiled with llvm-mingw (clang, lld and libc++) from either host, using `backend/cmake/toolchains/llvm-mingw.cmake`. It's a single statically linked exe. Clang writes CodeView, so each build also produces `GW_Launcher.pdb`, which Visual Studio and WinDbg read. The exe itself has no symbols.

The WebView2 headers are in `backend/third_party/webview2`, and `WebView2Loader.dll` is loaded at runtime.

### Linux

The Linux launcher is built with the host's compiler (GCC or Clang, C++20), using CMake and Ninja. It's packed into `GW_Launcher.AppImage` by `backend/packaging/appimage/build-appimage.sh`, which needs `appimagetool` on `PATH` or `APPIMAGETOOL` set to it; otherwise it downloads a pinned copy into `.toolchain/`.

The Linux launcher embeds `GW_Launcher.cli.exe`, which is a Windows program built with llvm-mingw during the build.

The launcher's own symbols are split into `GW_Launcher.debug`, which the stripped binary links to, so gdb finds them beside it.

The launcher needs GTK 3 and WebKitGTK 4.1 at runtime. It opens them with `dlopen`, so there are no development packages to install, and a missing library shows a message instead of stopping the launch. Install the runtime packages to run it:
- Debian and Ubuntu: `libgtk-3-0 libwebkit2gtk-4.1-0`
- Fedora: `gtk3 webkit2gtk4.1`
- Arch: `gtk3 webkit2gtk-4.1`

Wine runs Guild Wars. The launcher offers to install it through the distribution's package manager, through `pkexec`. Steam accounts use Proton's Wine.

### The web page

`scripts/build.py` runs `npm install` and `npm run build` in `frontend/` before each build, so the page is always current. Node.js 22 is needed. CMake stops with an error when `frontend/dist/index.html` is missing, and the native build embeds it, gzip-compressed.

## IDEs

The bootstrap sets up:
- CLion: `.idea/` with the CMake profiles for each preset. Close CLion before bootstrapping, since it rewrites `.idea/` on exit.
- VS Code: `.vscode/` with clangd and CMake Tools, and their extensions.
- Visual Studio (Windows): `GW_Launcher.slnx`, with a project per target (`gwl_core`, `gwlauncher`) whose build commands run `scripts/build.py`. Run `python scripts\vs_solution.py` again after adding or removing source files.

## Running

- `backend/run-linux.sh` runs the release build with its data in `~/.local/share/gwlauncher-native`, separate from a normal install.
- `backend/dev.sh` runs the debug build and serves the page from Vite, so edits under `frontend/src` show without a rebuild. It needs `npm ci` in `frontend` first.

## Packaging

- `backend/packaging/appimage/build-appimage.sh <bin folder>` packs the Linux launcher in that folder into `GW_Launcher.AppImage` beside it. `scripts/build.py` runs it after a Linux build. The AppImage uses the host's GTK 3 and WebKitGTK 4.1.

## Environment overrides

- `GWLAUNCHER_HELPER`: the Windows command-line launcher to run under Wine, instead of the one built into the Linux launcher.
- `GWLAUNCHER_WINE`: the Wine binary to use.
- `GWL_DEV_URL`: the page's address in a debug run, set by `dev.sh`.

## Linux data

The launcher keeps its files in `$XDG_DATA_HOME/gwlauncher` (default `~/.local/share/gwlauncher`):
- `Accounts.json`, `Settings.json`
- `prefix/`: the Wine prefix
- `gwlauncher.sock`: the socket that a second start uses to reach the running launcher
- `steam-favicon.ico`: Steam's favicon, fetched from `store.steampowered.com` when a Steam account is first shown. Steam accounts show the helmet until it's there, and when it can't be fetched

`Settings.json` can set `SteamPath` (the Steam client's folder, the one with `legacycompat`) and `WinePath` (the Wine program) by hand. Empty means the launcher finds them, and the settings window shows what it found as the placeholder.

On Windows, accounts launch by restarting `GW_Launcher.exe` with `--launch <account.json> <timeout-ms> [--confirm]`. The timeout controls each mod DLL load and each wait for the game window and input readiness. The CLI and the existing `TimeoutOnModlaunch` settings field use milliseconds; the settings window displays whole seconds. This mode bypasses the UI and WebView2 initialization. Linux extracts its embedded `GW_Launcher.cli.exe` and runs the same launch mode under Wine.

Shared argument and unsigned-number parsing lives in `utils/Strings.h` and returns `std::optional<T>`. The frontend's `src/utils/numbers.ts` handles whole-second timeout conversion and validation.
