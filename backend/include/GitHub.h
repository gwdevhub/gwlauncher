// GitHub's releases API, shared by the launcher's own updates and gMod's. Each release lists its assets with a SHA-256 digest.

#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "Messages.h"

namespace gwl {

// An asset's download URL, and its SHA-256 digest in lower-case hex. The digest is empty when GitHub gave none.
struct ReleaseAsset {
    std::string download;
    std::string sha256;
};

// The releases of a repository, from its releases URL. Throws std::runtime_error with unreachable when GitHub can't be reached, or
// with a message of its own when the reply isn't a list of releases.
Json fetchReleases(const std::string& url, const std::string& tempName, const std::string& unreachable);

// Whether a release is published, rather than a draft or a prerelease.
bool isPublished(const Json& release);

// The asset with this name in the release. Nothing when the release has no such asset.
std::optional<ReleaseAsset> assetNamed(const Json& release, const std::string& name);

// Downloads url to dest in one curl call. Throws std::runtime_error with failure when it can't, and removes dest first.
void downloadFile(const std::string& url, const std::filesystem::path& dest, const std::string& failure);

// Whether the file's SHA-256 is the digest.
bool fileMatchesDigest(const std::filesystem::path& file, const std::string& digest);

}  // namespace gwl
