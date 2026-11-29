// GW Launcher's own update: putting a downloaded release in place of the running launcher, and the release's tag. The newest release
// is found by ModVersions, and the download by GitHub.h. A port of the Rust launcher's launcher_update, which follows the C#
// self-update. Releases are tagged r<revision>.0, where the revision is the commit count the release was built from.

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

// The commit count this build was made from. Zero when it isn't known, and then no update is checked for.
std::uint32_t currentBuild();

// The file an update replaces and a restart starts: the AppImage that is running, or else the executable. Implemented in
// platform/<os>/LauncherUpdate.cpp.
std::filesystem::path launcherInstallPath();

// Puts the downloaded release in place of the running launcher. The old files are kept until the swap has worked. Throws
// std::runtime_error with the reason when it fails. Implemented in platform/<os>/LauncherUpdate.cpp.
void installLauncherRelease(const std::filesystem::path& current, const std::filesystem::path& staged);

// Deletes what a previous update left beside the running launcher. Implemented in platform/<os>/LauncherUpdate.cpp.
void removeLauncherLeftovers(const std::filesystem::path& current);

}  // namespace gwl
