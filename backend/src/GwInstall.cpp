#include "GwInstall.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>

#include "GwNet.h"
#include "GwPe.h"
#include "utils/Files.h"

namespace gwl {

namespace fs = std::filesystem;

namespace {

const char* const kExeName = "Gw.exe";

// Whether the executable is the latest build, by the CRC ArenaNet sends for it. Any change to the bytes or the build changes it.
bool matchesLatest(const std::vector<std::uint8_t>& data, const gwnet::GwFileInfo& latest) {
    return gwnet::gwFileCrc(data, latest.fileId) == static_cast<std::uint32_t>(latest.crc);
}

// The folder the download is kept in, beside the launcher's data.
fs::path downloadFolder() {
    return fs::current_path() / "GwTemp";
}

// The state a job's callbacks share with the thread waiting for it.
struct JobWait {
    const GwReport* report = nullptr;
    std::mutex mutex;
    std::condition_variable ready;
    bool finished = false;
    gwnet::GwOutcome outcome = gwnet::GwOutcome::Current;
    std::string error;
};

void reportJobProgress(void* context, std::size_t received, std::size_t total) {
    const auto& wait = *static_cast<const JobWait*>(context);
    (*wait.report)("Downloading executable", static_cast<double>(received) / static_cast<double>(total ? total : 1));
}

void finishJob(void* context, const gwnet::GwFileInfo&, gwnet::GwOutcome outcome, const std::string& error) {
    auto& wait = *static_cast<JobWait*>(context);
    // Notified under the lock, so the waiting thread can't return and destroy the condition variable while it is still being signalled.
    std::lock_guard<std::mutex> lock(wait.mutex);
    wait.outcome = outcome;
    wait.error = error;
    wait.finished = true;
    wait.ready.notify_one();
}

// Runs a job for the latest Gw.exe at path on a pool worker and waits for it. Cancelling sets the job's flag, which stops it between chunks.
gwnet::GwOutcome runLatestJob(const fs::path& path, gwnet::GwMode mode, const GwReport& report, const std::atomic<bool>& cancel) {
    JobWait wait;
    wait.report = &report;
    auto jobCancel = std::make_shared<std::atomic<bool>>(false);
    gwnet::downloadLatest(path, mode, reportJobProgress, finishJob, &wait, jobCancel);
    std::unique_lock<std::mutex> lock(wait.mutex);
    while (!wait.ready.wait_for(lock, std::chrono::milliseconds(100), [&] { return wait.finished; })) {
        if (cancel.load()) {
            jobCancel->store(true);
        }
    }
    if (!wait.error.empty()) {
        throw std::runtime_error(wait.error);
    }
    return wait.outcome;
}

// Whether the path needs the latest Gw.exe copied to it, by a check-only job. A missing file or one that isn't that build needs it.
bool needsLatest(const fs::path& path, const GwReport& report, const std::atomic<bool>& cancel) {
    return runLatestJob(path, gwnet::GwMode::CheckOnly, report, cancel) == gwnet::GwOutcome::Outdated;
}

}  // namespace

fs::path installGw(const fs::path& folder, const GwReport& report, const std::atomic<bool>& cancel) {
    std::error_code error;
    fs::create_directories(folder, error);
    if (error) {
        throw std::runtime_error("Could not create " + pathToUtf8(folder) + ": " + error.message());
    }
    const fs::path exe = folder / kExeName;
    // The job checks the file on its own connection and downloads only when it isn't the latest build.
    if (runLatestJob(exe, gwnet::GwMode::Ensure, report, cancel) == gwnet::GwOutcome::Current) {
        report("Exe already downloaded", 1.0);
    } else {
        report("Saved executable", 1.0);
    }
    return exe;
}

bool gwIsOutdated(const fs::path& path, const gwnet::GwFileInfo& latest) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) {
        return false;
    }
    const std::vector<std::uint8_t> data = readFileBytes(path).value_or(Bytes());
    return isGwExecutable(data) && !matchesLatest(data, latest);
}

std::size_t updateGwClients(const std::vector<fs::path>& paths, const GwReport& report, const std::atomic<bool>& cancel) {
    const std::set<fs::path> unique(paths.begin(), paths.end());
    if (unique.empty()) {
        return 0;
    }
    // The update is the time the latest version is wanted fresh, so the cached answer is dropped before it's asked for again.
    gwnet::clearCachedLatestGwInfo();
    // Each path is checked on its own connection, before anything is downloaded.
    std::vector<fs::path> stale;
    for (const fs::path& path : unique) {
        if (needsLatest(path, report, cancel)) {
            stale.push_back(path);
        }
    }
    if (stale.empty()) {
        report("Every Gw.exe is up to date", 1.0);
        return 0;
    }
    const fs::path source = installGw(downloadFolder(), report, cancel);

    const double total = static_cast<double>(stale.size());
    std::size_t done = 0;
    for (const fs::path& path : stale) {
        report("Copying Gw.exe to client paths", static_cast<double>(done) / total);
        copyFile(source, path);
        done += 1;
    }
    report("Update completed", 1.0);
    return stale.size();
}

}  // namespace gwl
