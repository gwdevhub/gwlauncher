#include "GMod.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "utils/Files.h"
#include "utils/TimedCache.h"

namespace gwl {

namespace {

namespace fs = std::filesystem;

const char* const kReleases = "https://api.github.com/repos/gwdevhub/gMod/releases";
const char* const kAsset = "gMod.dll";

TimedCache<GModRelease> latestCache{std::chrono::minutes(5)};

}  // namespace

bool isUsableDll(const std::string& path) {
    const std::string bytes = textOf(readFileBytes(pathFromUtf8(path)).value_or(Bytes()));
    if (bytes.size() < 0x40 || bytes.compare(0, 2, "MZ") != 0) {
        return false;
    }
    const auto offset = static_cast<std::uint8_t>(bytes[0x3C]) | (static_cast<std::uint8_t>(bytes[0x3D]) << 8) |
                        (static_cast<std::uint8_t>(bytes[0x3E]) << 16) | (static_cast<std::uint8_t>(bytes[0x3F]) << 24);
    if (offset + 6 > bytes.size()) {
        return false;
    }
    return bytes.compare(offset, 4, std::string("PE\0\0", 4)) == 0 && static_cast<std::uint8_t>(bytes[offset + 4]) == 0x4c &&
           static_cast<std::uint8_t>(bytes[offset + 5]) == 0x01;
}

GModRelease latestGMod() {
    const Json releases = fetchReleases(kReleases, "gwl-gmod-releases.json", "Couldn't reach GitHub for gMod.dll.");
    for (const Json& release : releases) {
        if (!isPublished(release)) {
            continue;
        }
        const auto asset = assetNamed(release, kAsset);
        if (asset && !asset->download.empty()) {
            return *asset;
        }
    }
    throw std::runtime_error("The gwdevhub/gMod releases on GitHub don't include gMod.dll.");
}

GModRelease cachedLatestGMod() {
    return latestCache.get(latestGMod);
}

bool gModIsOutdated(const std::string& path, const GModRelease& latest) {
    return !latest.sha256.empty() && !fileMatchesDigest(pathFromUtf8(path), latest.sha256);
}

std::string downloadGMod(const std::string& folder, const ProgressReport& report, const std::atomic<bool>& cancel) {
    report("Finding the latest gMod release...", std::nullopt);
    const GModRelease latest = latestGMod();
    if (cancel.load()) {
        throw std::runtime_error(kCancelledMessage);
    }

    const fs::path target = pathFromUtf8(folder) / kAsset;
    const fs::path temp = pathFromUtf8(folder) / (std::string(kAsset) + ".download");
    report("Downloading gMod.dll...", std::nullopt);
    downloadFile(latest.download, temp, "Couldn't download gMod.dll.");
    if (cancel.load()) {
        fs::remove(temp);
        throw std::runtime_error(kCancelledMessage);
    }
    report("Checking gMod.dll...", std::nullopt);
    if (!latest.sha256.empty() && !fileMatchesDigest(temp, latest.sha256)) {
        fs::remove(temp);
        throw std::runtime_error("The downloaded gMod.dll didn't match its published SHA-256 digest, so it was discarded.");
    }
    if (!isUsableDll(pathToUtf8(temp))) {
        fs::remove(temp);
        throw std::runtime_error("The downloaded gMod.dll isn't a 32-bit Windows DLL, so it was discarded.");
    }
    fs::rename(temp, target);
    return pathToUtf8(target);
}

}  // namespace gwl
