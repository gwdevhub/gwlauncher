// An active texmod needs gMod.dll beside the launcher, so it's blocking when the file is missing. The fix downloads the latest one, and
// the reply comes once the download has finished. Updates to an existing gMod.dll are offered from the account's mod list instead.

#include <atomic>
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
    // invalid: a gMod.dll is there, but it isn't a 32-bit Windows DLL.
    GModIssue(std::string folder, bool invalid) : folder_(std::move(folder)), invalid_(invalid) {}

    int severity() const override { return kBlocking; }
    std::string message() const override {
        return invalid_ ? "gMod.dll next to the launcher isn't a 32-bit Windows DLL." : "Texmods need gMod.dll, which isn't next to the launcher.";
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
    std::string folder_;
    bool invalid_;
};

}  // namespace

std::unique_ptr<Issue> checkGModMissing(const Account& account) {
    // Texture mods run through gMod, which the launch looks for in the launcher's folder, as the Rust launcher does.
    const auto folder = std::filesystem::current_path();
    const ModSelection listed = accountSelection(account, folder, std::nullopt);
    if (listed.texmods.empty() || !listed.needsGmod()) {
        return nullptr;
    }
    const auto gmod = findGmod(folder, folder);
    if (gmod && isUsableDll(pathToUtf8(*gmod))) {
        return nullptr;
    }
    return std::make_unique<GModIssue>(pathToUtf8(folder), gmod.has_value());
}

}  // namespace gwl
