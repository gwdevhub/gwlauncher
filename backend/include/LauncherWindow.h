// The base of the launcher's windows. Closing one hides it, and the window is reused when it opens again. Only the account list keeps
// its page after it's hidden; the others free it at once, so reopening them shows their current state. A window answers through mayClose.

#pragma once

#include "Desktop.h"
#include "WebViewWindow.h"
#include "utils/Errors.h"

namespace launcher {

class LauncherWindow : public WebViewWindow {
public:
    explicit LauncherWindow(WindowOptions options, bool keepWhenHidden = false)
        : WebViewWindow(withProfileFolder(std::move(options), keepWhenHidden)) {}

protected:
    // Whether the window may be closed. A window that may be closed is hidden, and one that may not stays as it is.
    virtual bool mayClose() { return true; }
    // Runs once the window is hidden, so a check made there sees it as closed.
    virtual void onHidden() {}

#ifdef _WIN32
    // Retry recreates the web view. Cancel leaves the launcher, since the window can't show anything without it.
    void onWebViewFailure(const std::string& message) override {
        if (!gwl::confirmRetry(message)) {
            stopEventLoop();
            return;
        }
        const std::string error = gwl::captureError([this] { reload(); }, "Recreating the launcher interface failed: ");
        if (!error.empty()) reportFatalError(error);
    }
#endif

private:
    static WindowOptions withProfileFolder(WindowOptions options, bool keepWhenHidden) {
        options.webViewDataFolder = gwl::webViewDataFolder();
        if (!keepWhenHidden) {
            options.cooldown = std::chrono::seconds(0);
        }
        return options;
    }

    bool allowClose() final {
        if (mayClose()) {
            hide();
            onHidden();
        }
        return false;
    }
};

}  // namespace launcher
