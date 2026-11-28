#include "LauncherUpdate.h"

#include <cstdlib>
#include <stdexcept>

#include "GitHub.h"
#include "Messages.h"
#include "Process.h"
#include "utils/Files.h"
#include "utils/Strings.h"

#ifndef GWL_BUILD
#define GWL_BUILD 0
#endif

namespace gwl {

namespace {

const char* const kReleasesUrl = "https://api.github.com/repos/gwdevhub/gwlauncher/releases";

}  // namespace

std::optional<std::uint32_t> revisionOfTag(const std::string& tag) {
    if (tag.empty() || tag[0] != 'r') {
        return std::nullopt;
    }
    const std::string rest = tag.substr(1);
    const std::string number = rest.substr(0, rest.find('.'));
    if (number.size() > 9) {
        return std::nullopt;
    }
    return stringToUint32(number);
}

std::optional<LauncherRelease> releaseFromJson(const Json& releases) {
    const char* const asset = launcherAssetName();
    for (const Json& release : releases) {
        if (!isPublished(release)) {
            continue;
        }
        const auto revision = release.contains("tag_name") && release["tag_name"].is_string() ? revisionOfTag(release["tag_name"])
                                                                                               : std::nullopt;
        if (!revision) {
            return std::nullopt;
        }
        LauncherRelease result;
        result.revision = *revision;
        result.notes = release.value("body", std::string());
        result.url = release.value("html_url", std::string());
        // A platform that updates from its release page needs no asset, so only the release's metadata is read.
        if (!asset) {
            return result;
        }
        const auto found = assetNamed(release, asset);
        if (!found) {
            return std::nullopt;
        }
        if (found->sha256.empty()) {
            throw std::runtime_error("GitHub gave no checksum for the update.");
        }
        if (found->download.empty()) {
            throw std::runtime_error("GitHub gave no download for the update.");
        }
        result.download = found->download;
        result.sha256 = found->sha256;
        return result;
    }
    return std::nullopt;
}

std::optional<LauncherRelease> latestLauncherRelease() {
    const char* override = std::getenv("GWLAUNCHER_RELEASES_URL");
    const std::string url = override && *override ? override : kReleasesUrl;
    return releaseFromJson(fetchReleases(url, "gwl-launcher-releases.json", "GitHub couldn't be reached."));
}

std::uint32_t currentBuild() {
    return static_cast<std::uint32_t>(GWL_BUILD);
}

void downloadLauncherRelease(const LauncherRelease& release, const std::filesystem::path& dest, const std::atomic<bool>& cancel,
                             const ProgressReport& report) {
    if (cancel.load()) {
        throw std::runtime_error(kCancelledMessage);
    }
    report("Downloading the update...", 0.0);
    // The download is one curl call, so it can't be cancelled part way through, as the Rust launcher's chunked download can.
    downloadFile(release.download, dest, "The update couldn't be downloaded.");
    if (cancel.load()) {
        std::error_code error;
        std::filesystem::remove(dest, error);
        throw std::runtime_error(kCancelledMessage);
    }
    report("Checking the update...", 0.9);
    if (!fileMatchesDigest(dest, release.sha256)) {
        std::error_code error;
        std::filesystem::remove(dest, error);
        throw std::runtime_error("The download didn't match GitHub's checksum.");
    }
}

}  // namespace gwl
