#include "ModVersions.h"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <utility>

#include "Wof.h"
#include "utils/Files.h"
#include "utils/Strings.h"

namespace gwl {

namespace fs = std::filesystem;

namespace {

struct KnownBinary {
    const char* fileName;
    const char* repo;
};

const KnownBinary kKnown[] = {
    {"GWToolboxdll.dll", "gwdevhub/GWToolboxpp"},
    {"gMod.dll", "gwdevhub/gmod"},
    {"GW_Launcher.AppImage", "gwdevhub/gwlauncher"},
    {"GW_Launcher.exe", "gwdevhub/gwlauncher"},
};

// Makes the check run one call at a time.
std::mutex checkMutex;

const KnownBinary* knownBinary(const std::string& fileName) {
    for (const KnownBinary& known : kKnown) {
        if (lowerCase(fileName) == lowerCase(known.fileName)) {
            return &known;
        }
    }
    return nullptr;
}

// The releases URL. GWLAUNCHER_RELEASES_URL points the launcher's own releases at another copy of the JSON, for testing the update flow.
std::string releasesUrl(const std::string& repo) {
    const char* override = std::getenv("GWLAUNCHER_RELEASES_URL");
    if (repo == "gwdevhub/gwlauncher" && override && *override) {
        return override;
    }
    return "https://api.github.com/repos/" + repo + "/releases";
}

// The newest published release with the binary. Throws std::runtime_error when GitHub can't be reached or has no such release.
ModVersion latestRelease(const KnownBinary& known) {
    const std::string repo = known.repo;
    const Json releases = fetchReleases(releasesUrl(repo), "Couldn't reach GitHub for " + std::string(known.fileName) + ".");
    for (const Json& release : releases) {
        if (!isPublished(release)) {
            continue;
        }
        const auto asset = assetNamed(release, known.fileName);
        if (!asset || asset->download.empty()) {
            continue;
        }
        ModVersion version;
        version.fileName = known.fileName;
        version.repo = repo;
        version.tag = release.value("tag_name", std::string());
        version.notes = release.value("body", std::string());
        version.releaseUrl = release.value("html_url", std::string());
        version.asset = *asset;
        return version;
    }
    throw std::runtime_error("The " + repo + " releases on GitHub don't include " + known.fileName + ".");
}

}  // namespace

std::vector<ModVersion> checkModVersions(const std::vector<std::string>& paths) {
    std::lock_guard<std::mutex> lock(checkMutex);
    std::vector<ModVersion> versions;
    for (const std::string& path : paths) {
        const fs::path file = pathFromUtf8(path);
        const KnownBinary* known = knownBinary(pathToUtf8(file.filename()));
        std::error_code error;
        // A link counts as present even when it's dangling, so a compacted file isn't offered for install over itself.
        const bool installed = fs::is_symlink(file, error) || fs::exists(file, error);
        if (!known || (installed && (!fs::is_regular_file(file, error) || wofProblem(file) || wofAlgorithm(file)))) {
            continue;
        }
        ModVersion version;
        try {
            version = latestRelease(*known);
        } catch (const std::exception&) {
            // The check is quiet when GitHub can't be reached, as the launcher's other update checks are.
            continue;
        }
        version.path = path;
        version.installed = installed;
        version.needsUpdate = !installed || (!version.asset.sha256.empty() && !fileMatchesDigest(file, version.asset.sha256));
        versions.push_back(std::move(version));
    }
    return versions;
}

Json modVersionsJson(const std::vector<ModVersion>& versions) {
    Json list = Json::array();
    for (const ModVersion& version : versions) {
        list.push_back(Json{
            {"path", version.path},
            {"file_name", version.fileName},
            {"repo", version.repo},
            {"tag", version.tag},
            {"release_notes", version.notes},
            {"release_url", version.releaseUrl},
            {"download_url", version.asset.download},
            {"sha256", version.asset.sha256},
            {"installed", version.installed},
            {"needs_update", version.needsUpdate},
        });
    }
    return list;
}

}  // namespace gwl
