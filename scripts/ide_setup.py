"""Copies the IDE settings in bootstrap/ into the checkout and enables the CMake presets for the JetBrains IDEs and VS Code."""

import glob
import os
import re
import shutil
import subprocess

from common import IS_WINDOWS, LOG_DIR, REPO_ROOT, TOOLCHAIN_DIR, capture, PRESETS, PLATFORMS, DEFAULT_PRESET, preset_name

VSCODE_EXTENSIONS = ["llvm-vs-code-extensions.vscode-clangd", "ms-vscode.cmake-tools"]
PLATFORM_PRESETS = [preset_name(platform, preset) for platform in (("windows",) if IS_WINDOWS else PLATFORMS)
                    for preset in PRESETS]
SELECTED_PROFILE = os.environ.get("SELECTED_PROFILE", preset_name("windows" if IS_WINDOWS else "linux", DEFAULT_PRESET))


def copy_settings(log, source, destination):
    backup = os.path.join(destination, "bootstrap-backup")
    for name in sorted(os.listdir(source)):
        if name.startswith("README"):
            continue
        os.makedirs(destination, exist_ok=True)
        target = os.path.join(destination, name)
        if os.path.lexists(target):
            os.makedirs(backup, exist_ok=True)
            remove(os.path.join(backup, name))
            shutil.copy2(target, os.path.join(backup, name))
            remove(target)
        shutil.copy2(os.path.join(source, name), target)
        log.note("copied " + name)


def remove(path):
    if os.path.isdir(path) and not os.path.islink(path):
        shutil.rmtree(path)
    elif os.path.lexists(path):
        os.remove(path)


def read(path):
    with open(path, encoding="utf-8") as file:
        return file.read()


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as file:
        file.write(text)


def copy_clion_settings(log):
    log.step("copying CLion settings from bootstrap/idea/ into .idea/")
    copy_settings(log, os.path.join(REPO_ROOT, "bootstrap", "idea"), os.path.join(REPO_ROOT, ".idea"))


def copy_vscode_settings(log):
    log.step("copying VS Code settings from bootstrap/vscode/ into .vscode/")
    copy_settings(log, os.path.join(REPO_ROOT, "bootstrap", "vscode"), os.path.join(REPO_ROOT, ".vscode"))


def install_vscode_extensions(log):
    code = shutil.which("code")
    if not code:
        log.step("VS Code ('code') is not on PATH; its settings are in .vscode/, but no extensions were installed")
        return
    log.step("installing VS Code extensions that are missing")
    installed = (capture([code, "--list-extensions"]) or "").lower().split()
    for extension in VSCODE_EXTENSIONS:
        if extension.lower() in installed:
            log.note(extension + " already installed")
        elif subprocess.call([code, "--install-extension", extension]) != 0:
            log.note("could not install %s (marketplace error); re-run the bootstrap to retry" % extension)


def configuration(name):
    return '      <configuration PROFILE_NAME="%s" ENABLED="true" FROM_PRESET="true" />' % name


CMAKE_COMPONENTS = (
    '  <component name="CMakePresetLoader"><![CDATA[{\n  "useNewFormat": true\n}]]></component>\n'
    '  <component name="CMakeProjectFlavorService">\n    <option name="flavorId" value="CMakePlainProjectFlavor" />\n  </component>\n'
    '  <component name="CMakeReloadState">\n    <option name="reloaded" value="true" />\n  </component>\n'
    '  <component name="CMakeSettings">\n    <configurations>\n%s\n    </configurations>\n  </component>\n'
)


def set_clion_profiles(log):
    """Writes the CMake profiles (one per preset, enabled) into the JetBrains workspace.xml, with the components CLion keeps
    for a configured preset project. Without them CLion finds no CMake project and offers no configurations."""
    workspace = os.path.join(REPO_ROOT, ".idea", "workspace.xml")
    if os.path.isfile(workspace):
        text = read(workspace)
        shutil.copy2(workspace, workspace + ".bootstrap-backup")
    else:
        os.makedirs(os.path.dirname(workspace), exist_ok=True)
        text = '<?xml version="1.0" encoding="UTF-8"?>\n<project version="4">\n</project>\n'
    text = re.sub(r'\s*<component name="(CMakePresetLoader|CMakeProjectFlavorService|CMakeReloadState|CMakeSettings)"[^>]*?'
                  r'(/>|>.*?</component>)', "", text, flags=re.S)
    profiles = "\n".join(configuration(name) for name in PLATFORM_PRESETS)
    block = CMAKE_COMPONENTS % profiles
    text = text.replace("</project>", block + "</project>", 1)
    target = '<component name="ExecutionTargetManager" SELECTED_TARGET="CMakeBuildProfile:%s" />' % SELECTED_PROFILE
    text, count = re.subn(r'<component name="ExecutionTargetManager"[^>]*/>', lambda _: target, text, count=1)
    if count == 0:
        text = text.replace("</project>", "  %s\n</project>" % target, 1)
    write(workspace, text)
    log.step("enabled the CMake profiles (%s) and selected %s" % (", ".join(PLATFORM_PRESETS), SELECTED_PROFILE))


# The CLion Flatpak can't run the host's CMake, Ninja or GDB, so each is reached through a wrapper that calls
# flatpak-spawn --host (which exists only inside the sandbox). Outside a Flatpak the wrapper runs the tool directly.
HOST_TOOLS_DIR = os.path.join(TOOLCHAIN_DIR, "host-tools", "bin")
HOST_TOOLS = ("cmake", "ninja", "gdb")
WRAPPER = """#!/bin/bash
# Generated by scripts/ide_setup.py. Runs the host's %(tool)s, through flatpak-spawn when started from a Flatpak IDE.
if [ -n "$FLATPAK_ID" ]; then
    exec flatpak-spawn --host --directory="$PWD" %(path)s "$@"
fi
exec %(path)s "$@"
"""


def write_host_tools(log):
    if IS_WINDOWS:
        return
    os.makedirs(HOST_TOOLS_DIR, exist_ok=True)
    for tool in HOST_TOOLS:
        path = shutil.which(tool)
        if not path:
            log.note("%s not found on the host; skipping it" % tool)
            continue
        wrapper = os.path.join(HOST_TOOLS_DIR, tool)
        write(wrapper, WRAPPER % {"tool": tool, "path": path})
        os.chmod(wrapper, 0o755)
    log.step("wrote the host tool wrappers into .toolchain/host-tools/bin/")


def clion_options_dir():
    base = os.path.expanduser("~/.var/app/com.jetbrains.CLion/config/JetBrains")
    versions = [path for path in glob.glob(os.path.join(base, "CLion[0-9]*")) if re.search(r"CLion\d+\.\d+$", path)]
    if not versions:
        return None
    newest = max(versions, key=lambda path: [int(n) for n in re.findall(r"\d+", os.path.basename(path))])
    return os.path.join(newest, "options")


def set_clion_cmake_path(log):
    """Points CLion's Default toolchain at the wrappers' cmake and gdb. A toolchain left pointing at a missing folder (from
    another project's setup) stops CLion from ever loading the CMake project."""
    options = clion_options_dir()
    file = os.path.join(options, "linux", "toolchains.xml") if options else None
    if not file or not os.path.isfile(file):
        log.note("CLion has no toolchains.xml yet (start CLion once, then re-run the bootstrap)")
        return
    text = read(file)
    if not re.search(r'<toolchain [^>]*name="Default"', text):
        log.note("CLion's toolchains.xml has no Default toolchain yet (start CLion once, then re-run the bootstrap)")
        return
    cmake = os.path.join(HOST_TOOLS_DIR, "cmake")
    gdb = os.path.join(HOST_TOOLS_DIR, "gdb")
    ninja = os.path.join(HOST_TOOLS_DIR, "ninja")

    def fix(match):
        tag = match.group(0)
        for attribute in ("customCMakePath", "customNinjaPath", "debuggerKind", "customGDBPath"):
            tag = re.sub(r'\s+%s="[^"]*"' % attribute, "", tag)
        return tag.replace("<toolchain ", '<toolchain customCMakePath="%s" customNinjaPath="%s" debuggerKind="CUSTOM_GDB" '
                           'customGDBPath="%s" ' % (cmake, ninja, gdb), 1)

    shutil.copy2(file, file + ".bootstrap-backup")
    write(file, re.sub(r'<toolchain [^>]*name="Default"[^>]*/>', fix, text, count=1))
    log.step("set CLion's Default toolchain to the wrappers: CMake %s, Ninja %s, GDB %s" % (cmake, ninja, gdb))
