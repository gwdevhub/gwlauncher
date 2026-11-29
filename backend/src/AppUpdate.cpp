// GW Launcher's own update, as the launcher's AppState runs it: the startup check, and the prompt, download and restart the shared
// update flow gives it.

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "AppState.h"
#include "LauncherUpdate.h"
#include "ModVersions.h"
#include "Progress.h"
#include "Instance.h"
#include "Process.h"
#include "Shell.h"
#include "utils/Files.h"
#include "WebViewWindow.h"
#include "AccountListWindow.h"

namespace launcher {

void AppState::checkLauncherUpdate() {
    std::thread([this] {
        const std::filesystem::path current = gwl::launcherInstallPath();
        gwl::removeLauncherLeftovers(current);
        // A build that doesn't know its commit count doesn't check for updates.
        const std::uint32_t build = gwl::currentBuild();
        if (build == 0) {
            return;
        }
        std::optional<gwl::LauncherRelease> release;
        for (const gwl::ModVersion& version : gwl::checkModVersions({gwl::pathToUtf8(current)})) {
            const auto revision = gwl::revisionOfTag(version.tag);
            // The file must differ from the newest release, and that release must be newer than this build, so a local build isn't
            // offered an older release.
            if (!version.installed || !version.needsUpdate || !revision || *revision <= build) {
                continue;
            }
            gwl::LauncherRelease found;
            found.revision = *revision;
            found.notes = version.notes;
            found.url = version.releaseUrl;
            found.download = version.asset.download;
            found.sha256 = version.asset.sha256;
            release = found;
        }
        if (!release) {
            return;
        }
        runOnUiThread([this, release] {
            availableUpdate = release;
            if (list) {
                list->emit("refresh", Json());
            }
            if (settings.promptForUpdates) {
                openLauncherUpdatePrompt(*release);
            }
        });
    }).detach();
}

void AppState::openLauncherUpdatePrompt(const gwl::LauncherRelease& release) {
    UpdateOffer offer;
    offer.promptTitle = "GW Launcher update";
    offer.message = "GW Launcher r" + std::to_string(release.revision) + " is available (current: r" + std::to_string(gwl::currentBuild()) + ").";
    offer.notes = release.notes;
    offer.releaseUrl = release.url;
    offer.asset = gwl::ReleaseAsset{release.download, release.sha256};
    offer.title = "Updating GW Launcher";
    offer.heading = "Downloading the latest GW Launcher";
    offer.note = "Restarts after updating.";
    offer.failure = "GW Launcher couldn't be updated";
    offer.target = executable;
    const std::filesystem::path current = executable;
    offer.install = [current](const std::filesystem::path& staged) { gwl::installLauncherRelease(current, staged); };
    offerUpdate(offer, [this](bool updated) {
        if (updated) {
            restart();
        }
    });
}

void AppState::offerUpdate(const UpdateOffer& offer, std::function<void(bool updated)> done) {
    const Json prompt{
        {"title", offer.promptTitle},
        {"message", offer.message},
        {"notes", offer.notes},
        {"releaseUrl", offer.releaseUrl},
    };
    openPrompt("update", prompt, 460, 420, [this, offer, done](std::optional<std::size_t> answer) {
        if (!answer || *answer != 1) {
            done(false);
            return;
        }
        if (offer.asset.download.empty()) {
            // Nothing is downloaded: the release page has the file.
            gwl::openUrl(offer.releaseUrl);
            done(false);
            return;
        }
        const Json popup{
            {"title", offer.title},
            {"heading", offer.heading},
            {"note", offer.note},
            {"cancellable", true},
            {"failure", offer.failure},
        };
        // Staged beside the file it replaces, under a name of its own, so updates to different files never share a download.
        const std::filesystem::path staged = offer.target.parent_path() / ("." + offer.target.filename().string() + ".download");
        runWithProgress(
            popup,
            [offer, staged](const gwl::ProgressReport& report, const std::atomic<bool>& cancel) {
                gwl::downloadAsset(offer.asset, staged, cancel, report, "the update");
                try {
                    offer.install(staged);
                } catch (...) {
                    std::error_code error;
                    std::filesystem::remove(staged, error);
                    throw;
                }
            },
            [done](const std::optional<std::string>& failure) { done(!failure); });
    });
}

void AppState::restart() {
    // A fresh launcher would be handed its start by this one, and this one is about to exit, so it stops answering first.
    gwl::stopListeningForRequests();
    std::vector<std::string> command{gwl::pathToUtf8(executable)};
    command.insert(command.end(), launchArguments.begin(), launchArguments.end());
    gwl::runProgramDetached(command);
    stopEventLoop();
}

}  // namespace launcher
