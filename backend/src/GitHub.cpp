#include "GitHub.h"

#include <stdexcept>

#include "Curl.h"
#include "utils/Crypto.h"
#include "utils/Files.h"
#include "utils/Strings.h"

namespace gwl {

namespace fs = std::filesystem;

namespace {

bool isReleaseList(const std::string& body) {
    const Json list = Json::parse(body, nullptr, false);
    return !list.is_discarded() && list.is_array();
}

}  // namespace

Json fetchReleases(const std::string& url, const std::string& unreachable) {
    CurlRequest request;
    request.url = url;
    request.options = {"-H", "User-Agent: GWLauncher", "-H", "Accept: application/vnd.github+json"};
    request.valid = isReleaseList;
    const auto body = curlFetch(request);
    if (!body) {
        throw std::runtime_error(unreachable);
    }
    const Json releases = Json::parse(*body, nullptr, false);
    if (releases.is_discarded() || !releases.is_array()) {
        throw std::runtime_error("GitHub sent a reply that wasn't a release list.");
    }
    return releases;
}

bool isPublished(const Json& release) {
    return !release.value("draft", false) && !release.value("prerelease", false);
}

std::optional<ReleaseAsset> assetNamed(const Json& release, const std::string& name) {
    if (!release.contains("assets") || !release["assets"].is_array()) {
        return std::nullopt;
    }
    for (const Json& item : release["assets"]) {
        if (item.value("name", std::string()) != name) {
            continue;
        }
        ReleaseAsset asset;
        asset.download = item.value("browser_download_url", std::string());
        const std::string digest = item.value("digest", std::string());
        const std::string prefix = "sha256:";
        if (digest.compare(0, prefix.size(), prefix) == 0) {
            asset.sha256 = digest.substr(prefix.size());
        }
        return asset;
    }
    return std::nullopt;
}

void downloadFile(const std::string& url, const fs::path& dest, const std::string& failure) {
    CurlRequest request;
    request.url = url;
    request.output = dest;
    if (!curlFetch(request)) {
        throw std::runtime_error(failure);
    }
}

bool fileMatchesDigest(const fs::path& file, const std::string& digest) {
    return sha256Hex(readFileBytes(file).value_or(Bytes())) == lowerCase(digest);
}

void downloadAsset(const ReleaseAsset& asset, const fs::path& dest, const std::atomic<bool>& cancel, const ProgressReport& report,
                   const std::string& name) {
    if (asset.sha256.empty()) {
        throw std::runtime_error("GitHub gave no checksum for " + name + ".");
    }
    if (cancel.load()) {
        throw std::runtime_error(kCancelledMessage);
    }
    report("Downloading " + name + "...", 0.0);
    // The download is one curl call, so it can't be cancelled part way through, as the Rust launcher's chunked download can.
    downloadFile(asset.download, dest, "Couldn't download " + name + ".");
    if (cancel.load()) {
        std::error_code error;
        fs::remove(dest, error);
        throw std::runtime_error(kCancelledMessage);
    }
    report("Checking " + name + "...", 0.9);
    if (!fileMatchesDigest(dest, asset.sha256)) {
        std::error_code error;
        fs::remove(dest, error);
        throw std::runtime_error("The download of " + name + " didn't match GitHub's checksum.");
    }
}

}  // namespace gwl
