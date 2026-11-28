#include "GitHub.h"

#include <stdexcept>

#include "Process.h"
#include "utils/Crypto.h"
#include "utils/Files.h"
#include "utils/Strings.h"

namespace gwl {

namespace fs = std::filesystem;

Json fetchReleases(const std::string& url, const std::string& tempName, const std::string& unreachable) {
    const fs::path dest = fs::temp_directory_path() / tempName;
    if (runProgram({"curl", "-sfL", "-H", "User-Agent: GWLauncher", "-H", "Accept: application/vnd.github+json", "-o", pathToUtf8(dest), url}) != 0) {
        throw std::runtime_error(unreachable);
    }
    const Json releases = Json::parse(textOf(readFileBytes(dest).value_or(Bytes())), nullptr, false);
    std::error_code error;
    fs::remove(dest, error);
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
    if (runProgram({"curl", "-sfL", "-o", pathToUtf8(dest), url}) != 0) {
        std::error_code error;
        fs::remove(dest, error);
        throw std::runtime_error(failure);
    }
}

bool fileMatchesDigest(const fs::path& file, const std::string& digest) {
    return sha256Hex(readFileBytes(file).value_or(Bytes())) == lowerCase(digest);
}

}  // namespace gwl
