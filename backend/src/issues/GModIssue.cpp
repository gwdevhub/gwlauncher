// An active texmod needs gMod.dll beside the launcher. It's blocking when the file is missing, and a warning when it's older than the
// latest release. The fix downloads the latest one, and the reply comes once the download has finished.

#include <atomic>
#include <exception>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

#include "GMod.h"
#include "Issue.h"
#include "Launch.h"
#include "MachineFacts.h"
#include "ModFiles.h"
#include "Process.h"
#include "Progress.h"
#include "WebViewWindow.h"
#include "utils/Files.h"

namespace gwl {

namespace {

class GModIssue : public Issue {
public:
    GModIssue(bool missing, std::string folder) : missing_(missing), folder_(std::move(folder)) {}

    int severity() const override { return missing_ ? kBlocking : kWarning; }
    std::string message() const override {
        return missing_ ? "Texmods need gMod.dll, which isn't next to the launcher." : "gMod.dll is out of date.";
    }

    void describe(Json& json) const override { json["canDownloadGMod"] = true; }

    void fix(Reply reply, const JobRunner& runJob) override {
        const Json popup{
            {"title", "Downloading gMod"},
            {"heading", "Downloading gMod.dll"},
            {"cancellable", true},
            {"failure", "gMod.dll couldn't be downloaded"},
        };
        const std::string folder = folder_;
        runJob(
            popup,
            [folder](const ProgressReport& report, const std::atomic<bool>& cancel) { downloadGMod(folder, report, cancel); },
            [reply](const std::optional<std::string>& failure) {
                reply.result(failure ? Json(nullptr) : Json("gMod.dll downloaded."));
            });
    }

private:
    bool missing_;
    std::string folder_;
};

}  // namespace

std::unique_ptr<Issue> checkGModMissing(const Account& account) {
    // Texture mods run through gMod, which the launch looks for in the launcher's folder, as the Rust launcher does.
    const auto folder = std::filesystem::current_path();
    const ModSelection selection = accountSelection(account, folder, findGmod(folder, folder));
    if (selection.texmods.empty() || !selection.needsGmod()) {
        return nullptr;
    }
    return std::make_unique<GModIssue>(true, pathToUtf8(folder));
}

std::unique_ptr<Issue> checkGModOutdated(const Account& account) {
    const auto folder = std::filesystem::current_path();
    const auto gmod = findGmod(folder, folder);
    if (!gmod || accountSelection(account, folder, gmod).texmods.empty()) {
        return nullptr;
    }
    GModRelease latest;
    try {
        latest = cachedLatestGMod();
    } catch (const std::exception&) {
        // The check is quiet when GitHub can't be reached, as the launcher's own update check is.
        return nullptr;
    }
    if (!gModIsOutdated(pathToUtf8(*gmod), latest)) {
        return nullptr;
    }
    return std::make_unique<GModIssue>(false, pathToUtf8(gmod->parent_path()));
}

}  // namespace gwl
