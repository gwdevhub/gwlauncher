#include "Modlist.h"
#include "utils/Files.h"

#include <chrono>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace gwl {

namespace fs = std::filesystem;

namespace {

const char* const kModlist = "modlist.txt";
// A virus scanner can hold a file for a moment after it's written, so a failed write is retried.
const int kWriteAttempts = 3;
const auto kRetryDelay = std::chrono::milliseconds(200);

std::optional<std::string> readText(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// Transient scanner locks are retried; writing and size verification belong to the shared writer.
std::optional<std::string> writeWithRetry(const fs::path& path, const std::string& text) {
    for (int attempt = 0; attempt < kWriteAttempts; ++attempt) {
        if (attempt > 0) {
            std::this_thread::sleep_for(kRetryDelay);
        }
        if (tryWriteFileBytes(path, bytesOf(text))) {
            return std::nullopt;
        }
    }
    return "Couldn't write and size-verify " + pathToUtf8(path) +
           ". Antivirus may have blocked or quarantined it; check its quarantine or add an exclusion for the Guild Wars and gMod folders.";
}

}  // namespace

std::unique_ptr<ModlistGuard> ModlistGuard::prepare(const std::vector<fs::path>& texmods, const std::optional<fs::path>& gmodDll,
                                                    const fs::path& gameExe) {
    if (!gmodDll || texmods.empty()) {
        return nullptr;
    }
    const fs::path gmodFile = gmodDll->parent_path() / kModlist;
    const fs::path gameFile = gameExe.parent_path() / kModlist;

    std::optional<std::string> gmodOriginal;
    std::error_code error;
    if (fs::exists(gmodFile, error)) {
        gmodOriginal = readText(gmodFile);
        if (!gmodOriginal) {
            throw std::runtime_error("Failed to read " + pathToUtf8(gmodFile));
        }
    }

    std::string list;
    for (std::size_t i = 0; i < texmods.size(); ++i) {
        if (i > 0) {
            list += "\n";
        }
        list += pathToUtf8(texmods[i]);
    }

    // Built before any write, so a failure partway through still puts the lists back when the guard unwinds.
    auto guard = std::unique_ptr<ModlistGuard>(new ModlistGuard(gmodFile, gmodOriginal, std::nullopt));
    if (const auto failure = writeWithRetry(gmodFile, list)) {
        throw std::runtime_error(*failure);
    }

    if (gameFile != gmodFile && fs::exists(gameFile, error)) {
        auto original = readText(gameFile);
        if (!original) {
            throw std::runtime_error("Failed to read " + pathToUtf8(gameFile));
        }
        // Saved before blanking, so the guard restores it even if the blank fails part way.
        guard->gameFile_ = std::make_pair(gameFile, *original);
        if (const auto failure = writeWithRetry(gameFile, "")) {
            throw std::runtime_error(*failure);
        }
    }
    return guard;
}

ModlistGuard::ModlistGuard(fs::path gmodFile, std::optional<std::string> gmodOriginal,
                           std::optional<std::pair<fs::path, std::string>> gameFile)
    : gmodFile_(std::move(gmodFile)), gmodOriginal_(std::move(gmodOriginal)), gameFile_(std::move(gameFile)) {}

ModlistGuard::~ModlistGuard() {
    // Reached on error paths too, where the launch error is already being reported, so a failed restore here is dropped.
    restore();
}

std::optional<std::string> ModlistGuard::restore() {
    if (restored_) {
        return std::nullopt;
    }
    restored_ = true;

    // With no original, the C# launcher leaves the file empty rather than removing it; that's kept here.
    std::optional<std::string> failure;
    std::error_code error;
    if (fs::exists(gmodFile_, error)) {
        failure = writeWithRetry(gmodFile_, gmodOriginal_.value_or(""));
    }
    if (gameFile_) {
        if (const auto gameFailure = writeWithRetry(gameFile_->first, gameFile_->second)) {
            failure = failure ? *failure + "\n" + *gameFailure : gameFailure;
        }
    }
    return failure;
}

}  // namespace gwl
