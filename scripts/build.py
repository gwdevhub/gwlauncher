#!/usr/bin/env python3
"""Builds GW Launcher with the host's toolchains into bin/<Configuration>/. The bootstrap scripts install the toolchain; the
IDEs build the same presets themselves, and this is the terminal equivalent (and what the Visual Studio projects run).

    python3 scripts/build.py                              # relwithdebinfo: the Windows launcher, and on Linux the Linux one too
    python3 scripts/build.py --preset release
    python3 scripts/build.py --platform windows --preset debug
    python3 scripts/build.py --clean                      # cleans the build folders built for this run
    python3 scripts/build.py --rebuild --target gwlauncher

The Windows launcher is cross-compiled with llvm-mingw and writes GW_Launcher.pdb. The Linux launcher is built with the
host's compiler, and on Linux is packed into GW_Launcher.AppImage (--no-appimage skips that). A Linux host also builds the
Windows command-line launcher the Linux launcher carries. Builds in one folder take turns, so Visual Studio can build the
projects in parallel. Each run is logged to logs/build-<timestamp>-<pid>.log.
"""

import require_python  # noqa: F401  (first: stops an old Python before anything else runs)

import argparse
import os
import re
import subprocess

import toolchain
from common import (BIN_DIR, COMPILER, CMAKE_HOST, IS_WINDOWS, LOG_DIR, PLATFORMS, PRESETS, REPO_ROOT, SOURCE_DIR, DEFAULT_PRESET,
                    Failure, FolderLock, Log, build_dir, capture, cmake_cache_value, config_bin_dir, find_cmake, find_tool,
                    main_guard, preset_name, run, timestamp)

CLANG_DIAGNOSTIC = re.compile(r"^(.+?):(\d+):(\d+): (error|warning|note)")
LAUNCHER_TARGET = "gwlauncher"
GUI_EXE = "GW_Launcher"


def parse_arguments():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--preset", choices=list(PRESETS), default=DEFAULT_PRESET)
    parser.add_argument("--platform", choices=PLATFORMS + ("all",), default="all",
                        help="windows, linux, or all (the default on Linux; Windows only on Windows)")
    parser.add_argument("--target", help="CMake target to build (default: everything)")
    parser.add_argument("--jobs", type=int, help="parallel build jobs (default: CMake's)")
    parser.add_argument("--clean", action="store_true", help="clean the build folders instead of building")
    parser.add_argument("--rebuild", action="store_true", help="clean, then build")
    parser.add_argument("--no-appimage", action="store_true", help="don't pack the Linux launcher into GW_Launcher.AppImage")
    parser.add_argument("--msvc-diagnostics", action="store_true",
                        help='write clang\'s "file:line:col: error" as "file(line,col): error" for Visual Studio')
    return parser.parse_args()


def platforms_requested(arguments):
    if arguments.platform == "all":
        return ["windows"] if IS_WINDOWS else list(PLATFORMS)
    if arguments.platform == "linux" and IS_WINDOWS:
        raise Failure("the Linux launcher is built on Linux; on Windows build --platform windows")
    return [arguments.platform]


def check_not_running(log):
    # A launcher running from bin/ locks its exe, and the build has to replace it.
    if IS_WINDOWS:
        output = capture(["tasklist", "/FI", "IMAGENAME eq GW_Launcher.exe", "/NH"]) or ""
        running = "GW_Launcher.exe" in output
    else:
        running = subprocess.call(["pgrep", "-x", GUI_EXE], stdout=subprocess.DEVNULL) == 0
    if running:
        raise Failure("close the running GW Launcher first: the build can't replace it")


def build_frontend(log):
    npm = find_tool("npm")
    if not npm:
        raise Failure("npm isn't on PATH, so the page can't be built; install Node.js 22 or run the bootstrap")
    frontend = os.path.join(REPO_ROOT, "frontend")
    log.step("building the page in frontend/")
    run(log, [npm, "install"], "npm install", cwd=frontend)
    run(log, [npm, "run", "build"], "the page build", cwd=frontend)


def git_build_number(log):
    count = capture(["git", "-C", REPO_ROOT, "rev-list", "--count", "HEAD"])
    return count.strip() if count else "0"


def configure(log, cmake, name, build_number):
    log.step("configuring %s" % name)
    run(log, [cmake, "--preset", name, "-DGWL_BUILD_NUMBER=" + build_number], "configure")


def build_platform(log, cmake, platform, arguments, build_number):
    name = preset_name(platform, arguments.preset)
    folder = build_dir(platform, arguments.preset)
    lock = FolderLock(folder, log)
    try:
        if not os.path.isfile(os.path.join(folder, "build.ninja")):
            configure(log, cmake, name, build_number)
        # Configuring again is cheap and keeps the build number current; ninja then rebuilds only what changed.
        elif cmake_cache_value(folder, "GWL_BUILD_NUMBER") != build_number:
            configure(log, cmake, name, build_number)
        jobs = ["-j", str(arguments.jobs)] if arguments.jobs else []
        target = ["--target", arguments.target] if arguments.target else []
        if arguments.clean or arguments.rebuild:
            log.step("cleaning " + name)
            run(log, [cmake, "--build", folder, "--target", "clean"], "clean")
        if arguments.clean and not arguments.rebuild:
            return
        log.step("building %s%s" % (name, " (" + arguments.target + ")" if arguments.target else ""))
        run(log, [cmake, "--build", folder] + target + jobs, "build")
    finally:
        lock.release()


def package_appimage(log, arguments):
    script = os.path.join(REPO_ROOT, "backend", "packaging", "appimage", "build-appimage.sh")
    log.step("packing GW_Launcher.AppImage")
    run(log, [script, config_bin_dir(arguments.preset)], "the AppImage build")


def report(log, arguments, platforms):
    folder = config_bin_dir(arguments.preset)
    expected = []
    if "windows" in platforms:
        expected += ["GW_Launcher.exe", "GW_Launcher.pdb"]
    if "linux" in platforms:
        expected += ["GW_Launcher", "GW_Launcher.debug"]
        if not arguments.no_appimage:
            expected += ["GW_Launcher.AppImage"]
    log.line("")
    log.line("Built into " + os.path.relpath(folder, REPO_ROOT) + ":")
    for name in expected:
        path = os.path.join(folder, name)
        if os.path.isfile(path):
            log.line("    %-24s %10d bytes" % (name, os.path.getsize(path)))
        else:
            log.line("    %-24s not produced" % name)


def main():
    arguments = parse_arguments()
    log = Log(os.path.join(LOG_DIR, "build-%s-%d.log" % (timestamp(), os.getpid())),
              (lambda line: CLANG_DIAGNOSTIC.sub(r"\1(\2,\3): \4", line)) if arguments.msvc_diagnostics else None)
    log.line("build log: " + log.path)
    platforms = platforms_requested(arguments)
    try:
        cmake = find_cmake()
        if not find_tool("ninja"):
            raise Failure("ninja isn't on PATH%s; run the bootstrap script" % (" or in Visual Studio" if IS_WINDOWS else ""))
        if "windows" in platforms:
            if not os.path.isfile(COMPILER):
                raise Failure("llvm-mingw isn't in .toolchain/; run scripts/toolchain.py or the bootstrap script")
        if "linux" in platforms and not IS_WINDOWS:
            toolchain.link_headers()
        if not (arguments.clean and not arguments.rebuild):
            check_not_running(log)
            os.makedirs(BIN_DIR, exist_ok=True)
            build_frontend(log)
        build_number = git_build_number(log)
        for platform in platforms:
            build_platform(log, cmake, platform, arguments, build_number)
            if platform == "linux" and not arguments.no_appimage and not (arguments.clean and not arguments.rebuild):
                package_appimage(log, arguments)
    except Failure as error:
        log.line("FAILED: %s" % error)
        raise
    if not (arguments.clean and not arguments.rebuild):
        report(log, arguments, platforms)
    log.step("done")


if __name__ == "__main__":
    main_guard(main)
