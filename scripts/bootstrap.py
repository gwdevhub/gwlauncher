#!/usr/bin/env python3
"""Sets this checkout up to build with llvm-mingw from the terminal, CLion, VS Code or Visual Studio. The native bootstrap.sh
/ bootstrap.bat check and install the prerequisites, then run this. It opens and builds nothing; the last lines say how.
Re-running is cheap: each step is skipped when its output is current.

  1. Checks out the submodules (WebViewWindow), when this is a git checkout.
  2. Copies the IDE settings in bootstrap/ into .idea/ (and on Linux .vscode/), backing up what they replace.
  3. Installs the pinned llvm-mingw into .toolchain/ (on Linux also the header links).
  4. Configures the relwithdebinfo presets into build/<host>/ (no build).
  5. Enables the CMake profiles for the JetBrains IDEs; Linux installs the VS Code extensions.
  6. Windows: writes GW_Launcher.slnx for Visual Studio.
"""

import require_python  # noqa: F401  (first: stops an old Python before anything else runs)

import argparse
import os

import ide_setup
import toolchain
from common import (CMAKE_HOST, DEFAULT_PRESET, IS_WINDOWS, LOG_DIR, PLATFORMS, REPO_ROOT, Failure, Log, find_tool, main_guard,
                    preset_name, run, timestamp)


def ensure_submodules(log):
    if not os.path.exists(os.path.join(REPO_ROOT, ".git")):
        return
    log.step("checking out the submodules in backend/third_party/")
    run(log, ["git", "-C", REPO_ROOT, "submodule", "update", "--init", "--recursive"])


def configure(log):
    cmake = find_tool("cmake")
    if not cmake:
        raise Failure("cmake not found on PATH; run the bootstrap script for this platform")
    platforms = ["windows"] if IS_WINDOWS else list(PLATFORMS)
    for platform in platforms:
        name = preset_name(platform, DEFAULT_PRESET)
        log.step("configuring the %s preset into build/%s/%s (no build)" % (name, CMAKE_HOST, name))
        run(log, [cmake, "--preset", name], "cmake configure")


def open_log(path):
    if not path:
        path = os.path.join(LOG_DIR, "bootstrap-%s.log" % timestamp())
    log = Log(path)
    if not IS_WINDOWS:
        latest = os.path.join(LOG_DIR, "bootstrap-latest.log")
        if os.path.lexists(latest):
            os.remove(latest)
        os.symlink(path, latest)
    return log


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--log", help="append to this log file (the native bootstrap passes the one it started)")
    log = open_log(parser.parse_args().log)
    log.line("bootstrap log: " + log.path)

    ensure_submodules(log)
    ide_setup.copy_clion_settings(log)
    if not IS_WINDOWS:
        ide_setup.copy_vscode_settings(log)
    toolchain.provision(log)
    if not IS_WINDOWS:
        ide_setup.write_host_tools(log)
        ide_setup.set_clion_cmake_path(log)
    configure(log)

    if IS_WINDOWS:
        ide_setup.set_clion_profiles(log)
        import vs_solution
        log.step("writing GW_Launcher.slnx")
        names = vs_solution.write_solution()
        log.note("%d projects: %s" % (len(names), ", ".join(names)))
    else:
        ide_setup.set_clion_profiles(log)
        ide_setup.install_vscode_extensions(log)

    log.step("done. Nothing was opened or built.")
    print_next_steps(log)


def print_next_steps(log):
    log.line()
    log.line("What to do next:")
    step = 1
    log.line("  %d. Open the project in one of:" % step)
    if IS_WINDOWS:
        log.line("       Visual Studio or Rider: GW_Launcher.slnx (configurations Debug, RelWithDebInfo and Release)")
        log.line("       CLion: this folder (CMake profiles windows-debug, windows-relwithdebinfo and windows-release)")
        log.line("       a terminal: python scripts\\build.py [--preset release]")
    else:
        log.line("       CLion: this folder (CMake profiles for linux and windows, debug, relwithdebinfo and release)")
        log.line("       VS Code: code %s (pick a preset in the CMake Tools status bar)" % REPO_ROOT)
        log.line("       a terminal: python3 scripts/build.py [--preset release]")
    log.line("  %d. Build. The launcher lands in bin/<Configuration>/ (GW_Launcher.exe and GW_Launcher.pdb on Windows)." % (step + 1))
    log.line("Re-running this bootstrap is safe and quick; do it after pulling changes to the toolchain or presets.")


if __name__ == "__main__":
    main_guard(main)
