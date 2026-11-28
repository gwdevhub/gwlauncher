#!/usr/bin/env bash
# Packs bin/linux/release/GW_Launcher into bin/linux/appimage/GW_Launcher.AppImage. Run build.sh linux first.
set -euo pipefail

root="$(cd "$(dirname "$0")/../../.." && pwd)"
binary="$root/bin/linux/release/GW_Launcher"
logo="$root/assets/gwlauncher-helmet.png"
out_dir="$root/bin/linux/appimage"
tool_version="1.9.1"
tool_url="https://github.com/AppImage/appimagetool/releases/download/$tool_version/appimagetool-x86_64.AppImage"
tool_sha256="ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"
tool_dir="$root/.toolchain/appimagetool-$tool_version"
tool="${APPIMAGETOOL:-$(command -v appimagetool || true)}"

if [[ ! -x "$binary" ]]; then
    echo "$binary isn't built: run build.sh linux first." >&2
    exit 1
fi

if [[ -z "$tool" ]]; then
    tool="$tool_dir/appimagetool-x86_64.AppImage"
    if [[ ! -x "$tool" ]] || ! echo "$tool_sha256  $tool" | sha256sum --check --status; then
        mkdir -p "$tool_dir"
        curl -fsSL -o "$tool.part" "$tool_url"
        if ! echo "$tool_sha256  $tool.part" | sha256sum --check --status; then
            rm -f "$tool.part"
            echo "appimagetool $tool_version didn't match its pinned SHA-256." >&2
            exit 1
        fi
        mv "$tool.part" "$tool"
        chmod +x "$tool"
    fi
fi

appdir="$out_dir/GW_Launcher.AppDir"
rm -rf "$appdir"
mkdir -p "$appdir/usr/bin" "$out_dir"
cp "$binary" "$appdir/usr/bin/GW_Launcher"
cp "$logo" "$appdir/gwlauncher.png"
cp "$root/backend/packaging/appimage/AppRun" "$appdir/AppRun"
cp "$root/backend/packaging/appimage/gwlauncher.desktop" "$appdir/gwlauncher.desktop"
chmod +x "$appdir/AppRun" "$appdir/usr/bin/GW_Launcher"

ARCH=x86_64 "$tool" --appimage-extract-and-run "$appdir" "$out_dir/GW_Launcher.AppImage"
rm -rf "$appdir"
echo "Built $out_dir/GW_Launcher.AppImage"
