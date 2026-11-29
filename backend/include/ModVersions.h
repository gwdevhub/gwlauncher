// The newest release of the binaries the launcher knows, checked against the files on disk. Each binary's repository is fixed. The
// releases are cached for ten minutes, and the check runs one call at a time.

#pragma once

#include <string>
#include <vector>

#include "GitHub.h"
#include "Messages.h"

namespace gwl {

// The newest release that has a binary, and the file on disk it was checked against.
struct ModVersion {
    // The file as it was given to the check, which the page matches its rows by.
    std::string path;
    // The file's name, which picked its repository.
    std::string fileName;
    std::string repo;
    std::string tag;
    std::string notes;
    std::string releaseUrl;
    // Where the release's binary is, and its SHA-256 digest.
    ReleaseAsset asset;
    // Whether the file is on disk. A missing file is offered for install.
    bool installed = true;
    // Whether the file on disk isn't the release's binary, or it's missing. False when GitHub gave no digest to compare with.
    bool needsUpdate = false;
};

// Checks each path named like a known binary: a file that's there must be an ordinary, uncompacted file. Unreachable releases have no entry.
std::vector<ModVersion> checkModVersions(const std::vector<std::string>& paths);

// The check's results as the page holds them: one object per version, in the order given.
Json modVersionsJson(const std::vector<ModVersion>& versions);

}  // namespace gwl
