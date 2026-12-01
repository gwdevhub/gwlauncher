#include "SteamIcon.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <system_error>
#include <thread>

#include "Curl.h"
#include "DataUrl.h"
#include "Launch.h"
#include "WebViewWindow.h"
#include "utils/Errors.h"
#include "utils/Files.h"
#include "utils/Images.h"

namespace gwl {

namespace fs = std::filesystem;

namespace {

const char* const kFavicon = "https://store.steampowered.com/favicon.ico";
const char* const kCacheFile = "steam-favicon.ico";
const std::uint32_t kIconSize = 64;

// The UI thread reads and writes this; the fetch thread only writes the file.
std::optional<std::string> cachedUrl;

fs::path cachePath() {
    return launcherDataDir() / kCacheFile;
}

// The PNG data URL of an icon file's bytes, or nothing when they aren't an icon.
std::optional<std::string> iconUrl(const Bytes& ico) {
    const auto frame = decodeLargestIcon(ico);
    if (!frame) {
        return std::nullopt;
    }
    return pngDataUrl(textOf(encodePng(scaleToFit(*frame, kIconSize))));
}

}  // namespace

std::optional<std::string> steamIconUrl() {
    if (!cachedUrl) {
        if (const auto bytes = readFileBytes(cachePath())) {
            cachedUrl = iconUrl(*bytes);
        }
    }
    return cachedUrl;
}

void fetchSteamIcon(const std::function<void()>& done) {
    static std::atomic<bool> started{false};
    if (steamIconUrl() || started.exchange(true)) {
        return;
    }
    std::thread([done] {
        const fs::path target = cachePath();
        fs::path temp = target;
        temp += ".download";
        std::error_code error;
        const auto failure = captureError([&] {
            fs::create_directories(target.parent_path());
            // -m bounds the wait, so an offline start doesn't hold the launcher up.
            CurlRequest request;
            request.url = kFavicon;
            request.options = {"-m", "15"};
            request.output = temp;
            curlFetch(request);
            const auto bytes = readFileBytes(temp);
            if (!bytes) throw std::runtime_error("Could not read the downloaded icon: " + pathToUtf8(temp));
            if (!iconUrl(*bytes)) throw std::runtime_error("The downloaded file isn't a valid icon: " + pathToUtf8(temp));
            if (!writeFileBytes(target, *bytes)) throw std::runtime_error("Could not write or size-verify the icon: " + pathToUtf8(target));
        }, "Could not update the Steam icon: ");
        fs::remove(temp, error);
        if (!failure.empty()) {
            runOnUiThread([failure] { showError(failure); });
            return;
        }
        runOnUiThread(done);
    }).detach();
}

}  // namespace gwl
