// GW Launcher's own updates: finding the newest release, downloading it, and putting it in place of the running launcher. A port of
// the Rust launcher's launcher_update, which follows the C# self-update. Releases are tagged r<revision>.0, where the revision is the
// commit count the release was built from.

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "Messages.h"
#include "Progress.h"

namespace gwl {

struct LauncherRelease {
    std::uint32_t revision = 0;
    std::string notes;
    std::string url;
    std::string download;
    std::string sha256;
};

// The revision a tag names, so r600.0 is 600. Nothing for a tag without one.
std::optional<std::uint32_t> revisionOfTag(const std::string& tag);

// The newest published release that has this platform's asset, from GitHub's releases. Nothing when there isn't one.
// Throws std::runtime_error when the asset has no checksum to check the download against.
std::optional<LauncherRelease> releaseFromJson(const Json& releases);

// The newest release, from GitHub. GWLAUNCHER_RELEASES_URL points it at another copy of the releases JSON, for testing the flow.
// Throws std::runtime_error when GitHub can't be reached.
std::optional<LauncherRelease> latestLauncherRelease();

// The commit count this build was made from. Zero when it isn't known, and then no update is checked for.
std::uint32_t currentBuild();

// Downloads the release to dest and checks it against its checksum, so a bad download never replaces the launcher. Throws
// std::runtime_error with the reason, or kCancelledMessage when cancelled.
void downloadLauncherRelease(const LauncherRelease& release, const std::filesystem::path& dest, const std::atomic<bool>& cancel,
                             const ProgressReport& report);

// The release asset the launcher downloads to update itself: GW_Launcher.exe on Windows, the AppImage on Linux. Nothing when this
// launcher can't update itself, so the update prompt opens the release page instead.
const char* launcherAssetName();

// The file an update replaces and a restart starts: the AppImage that is running, or else the executable. Implemented in
// platform/<os>/LauncherUpdate.cpp.
std::filesystem::path launcherInstallPath();

// Puts the downloaded release in place of the running launcher. The old files are kept until the swap has worked. Throws
// std::runtime_error with the reason when it fails. Implemented in platform/<os>/LauncherUpdate.cpp.
void installLauncherRelease(const std::filesystem::path& current, const std::filesystem::path& staged);

// Deletes what a previous update left beside the running launcher. Implemented in platform/<os>/LauncherUpdate.cpp.
void removeLauncherLeftovers(const std::filesystem::path& current);

}  // namespace gwl
