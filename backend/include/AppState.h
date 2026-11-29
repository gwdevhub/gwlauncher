// What the launcher's windows share: the page, the settings, the accounts, the jobs, and the windows opened from the list.

#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "Accounts.h"
#include "GitHub.h"
#include "Geometry.h"
#include "Instance.h"
#include "IssueChecker.h"
#include "LauncherUpdate.h"
#include "Messages.h"
#include "Progress.h"
#include "Settings.h"
#include "tray/Tray.h"
#include "WebViewWindow.h"
#include "WorkerPool.h"

namespace launcher {

class AccountListWindow;

// An update the launcher offers: the release to download, the file it replaces, and the text of the prompt and progress window.
struct UpdateOffer {
    std::string promptTitle;
    std::string message;
    std::string notes;
    std::string releaseUrl;
    gwl::ReleaseAsset asset;
    std::string title;
    std::string heading;
    std::string note;
    std::string failure;
    std::filesystem::path target;
    // Puts the downloaded file in place of target. Throws std::runtime_error when it can't.
    std::function<void(const std::filesystem::path& staged)> install;
};

struct AppState {
    // Windows reads settings and accounts from beside the executable.
    explicit AppState(std::string page);

    // The workers for checks and other work that mustn't block the window. Declared first, so it's destroyed last.
    gwl::WorkerPool workers{gwl::kWorkerThreads};

    std::string page;
    gwl::Settings settings;
    std::vector<gwl::Account> accounts;
    std::string accountsError;
    // Accounts.json's password, when the file is encrypted, and whether it's still locked until the password is entered.
    std::optional<gwl::PasswordHash> accountsPassword;
    bool accountsLocked = false;
    // Opens Accounts.json at startup, with the remembered password when the file is encrypted. Defined in AppState.cpp.
    void openAccountsFile();
    // Opens the locked accounts with the password, and remembers it when asked. The reply is the page's message, or null.
    Json unlock(const std::string& password, bool remember);
    // Sets the password the accounts are encrypted with, or removes the encryption with an empty one. The reply is the page's message.
    Json setMasterPassword(const std::string& password);

    // The account list, which menu picks are sent to.
    AccountListWindow* list = nullptr;
    // Editors stay open once opened, hidden when closed, so they can be shown again.
    std::map<std::string, std::unique_ptr<WebViewWindow>> editors;
    // Menus are made each time one opens, and the old ones are closed then.
    std::vector<std::unique_ptr<WebViewWindow>> menus;

    // Runs a change to the accounts and saves them. Returns null, or the failure the page shows.
    Json changeAccounts(const std::function<void()>& change);

    // The page's startup state: settings, flags, the lock and any update.
    Json state();
    // Clears what state reads from the machine's installs, so the next state reads it again. Call after an install or a path change.
    void forgetInstallState();
    // The page the windows show: the built page with the user's stylesheet overrides, read each time a window opens.
    std::string pageHtml() const;

    // Checks the account on the workers, against the machine as it is now. done gets the issues on the window's thread.
    void checkAccount(const gwl::Account& account, std::function<void(const gwl::IssueChecker::Issues&)> done);
    // Runs the fix the page sent for the account at index. The reply is the message to show when something changed, or null.
    void fixIssue(std::size_t index, const Json& fix, Reply reply);

    // Shows the issue list for an account under key, or opens one with the page's arguments. Defined in IssuesWindow.cpp.
    void openIssues(const std::string& key, const Json& args);
    // Does what a request from a start asks for: launches the named account, or shows the list.
    void instanceRequest(const gwl::InstanceRequest& request);
    // Launches the account with the name, as a -launch start does: checked first, with its blocking issues shown, and a message when
    // no account has the name.
    void launchNamed(const std::string& name);

    // A quick launch is a -launch start with no launcher running: no list, tray or update check, only the account's start and the
    // windows it opens, and the launcher exits once they are done. Defined in QuickLaunch.cpp.
    bool quick = false;
    // The account a quick launch starts once Accounts.json is unlocked.
    std::optional<std::string> quickAccount;
    void quickLaunch(const std::string& name);
    // Ends a quick launch once nothing is starting and none of its windows are shown.
    void endQuickIfIdle();
    // Shows the settings window, or opens it. Defined in SettingsWindow.cpp.
    void openSettings();

    // Shows the editor under key, or opens one with the page's arguments. Defined in AccountEditWindow.cpp.
    void openEditor(const std::string& key, const Json& args);
    // Opens the context menu at the pointer, with the page's items. Defined in ContextMenuWindow.cpp.
    void openMenu(const Json& items);

    // Prompts. A choice goes to whoever asked: done gets the index picked, or nothing when the window closes unanswered.
    using ChoiceDone = std::function<void(std::optional<std::size_t>)>;
    void openChoice(const std::string& title, const std::string& message, const std::vector<std::string>& options, ChoiceDone done);
    // Opens a prompt with the page's view, of the given size. The prompt's id is set here. Defined in PromptWindow.cpp.
    void openPrompt(const std::string& view, Json prompt, int width, int height, ChoiceDone done);
    void answerChoice(std::uint64_t id, std::optional<std::size_t> answer);
    // A message window, reused when the same message is shown again. Defined in MessageWindow.cpp.
    void openMessage(const std::string& title, const std::string& text);

    std::uint64_t nextChoice = 1;
    std::map<std::uint64_t, ChoiceDone> pendingChoices;
    std::map<std::uint64_t, std::unique_ptr<WebViewWindow>> choiceWindows;
    std::map<std::string, std::unique_ptr<WebViewWindow>> messageWindows;
    std::map<std::string, std::unique_ptr<WebViewWindow>> issueWindows;
    std::unique_ptr<WebViewWindow> settingsWindow;

    // Launching. The names of the accounts being launched, and the account that started each running game, by its path.
    std::set<std::string> launching;
    std::map<std::string, std::size_t> startedBy;

    // Starts the account at args[0], as the list's Launch does. With suspended, the game waits for the user's answer. The
    // reply is the page's launch result, or the error text when launchNow or launchDefault fails. Defined in Launching.cpp.
    void launch(Reply reply, const Json& args, bool suspended, bool checkIssues);
    void launchDefault(Reply reply);

    // Starts the game on its own thread. done gets the failure, or nothing, back on the window's thread.
    // Checks the account (when checkFirst is set) and starts it behind one progress window. done gets the failure, or the launch's
    // blocking issues as the page's result when the checks stopped it.
    void startGameAsync(const gwl::Account& account, std::optional<std::size_t> index, bool suspended, bool checkFirst,
                        std::function<void(const std::optional<std::string>& failure, const std::optional<Json>& blocked)> done);

    // Keeps which game each account started right when the list changes: removed accounts drop out, and the others move.
    void accountRemoved(std::size_t index);
    void accountMoved(std::size_t from, std::size_t to);

    // The tray icon, present in tray mode. With it up, closing the list hides it instead of quitting.
    std::unique_ptr<gwl::TrayIcon> tray;
    // Cleared to stop the check that the desktop still has the tray.
    std::shared_ptr<std::atomic<bool>> trayWatch;
    // Where the tray icon was last clicked, so the list opens beside it.
    std::optional<ScreenRect> trayAnchor;
    // Whether a right click on the tray icon opened the list, which keeps it on screen when it loses focus. A left click's list hides.
    bool listOpenedByRightClick = false;
    // When the list was last shown. Focus lost before this doesn't hide it.
    std::chrono::steady_clock::time_point listShownAt{};
    // When focus loss last hid the list. The tray click that caused it reaches the tray after the list is already hidden.
    std::chrono::steady_clock::time_point listHiddenByFocusAt{};
    // Adds or removes the tray icon to match the tray setting. Without the icon the list is always shown.
    void applyTrayMode();
    // Whether the list has its title bar: always without the tray, and in tray mode only when the setting asks for it.
    bool listHasTitleBar() const;
    // Adds or removes the icon itself, as applyTrayMode's setting asks.
    void setTrayIcon();
    // Checks while the tray icon is up that the desktop still has it; when it doesn't, trayLost shows the list.
    void startTrayWatch();
    void trayLost();
    // Handles a tray click. Defined in TrayMode.cpp.
    void trayEvent(gwl::TrayAction action, int x, int y);
    // Shows the list beside the tray icon when there's an anchor, or in the middle of the screen without one.
    void showList(std::optional<ScreenRect> click, std::optional<ScreenRect> trayRect = std::nullopt);
    void showListAtStart();
    void hideList();
    // Remembers the list's place and size in the settings, while it's shown.
    void rememberListPlace();
    void saveSettings();

    // Guild Wars setup and Gw.exe updates. The state is only read or written on the window's thread; jobs reach it through runOnUiThread.
    struct SetupState {
        bool running = false;
        std::string line;
        std::optional<std::string> error;
    };
    SetupState setup;
    // The setup item the setup window lists: the default folder, and whether a Guild Wars install is already known.
    Json setupItems() const;
    // Starts the install into folder, or the default folder when it's blank. The reply is the page's message: an error, or null.
    Json startSetup(const std::string& folder);
    Json setupStatus() const;
    // Shows the setup window, or opens it. Defined in SetupWindow.cpp.
    void openSetup();
    std::unique_ptr<WebViewWindow> setupWindow;

    // Replaces each distinct account Gw.exe with the latest build, with the progress window showing it. The reply is the page's message.
    void startUpdateAll(Reply reply);
    // Cancels the job that's running, if any. The progress window stays until the page hides it.
    void cancelProgress();
    // Runs work on its own thread behind the progress window, which the popup describes. done gets the failure, or nothing.
    // Defined in Progress.cpp.
    // summary, when given, gives the finished message once the work is done, and that message keeps the window open until Done.
    void runWithProgress(const Json& popup, const gwl::ProgressWork& work, gwl::ProgressDone done,
                         std::function<std::string()> summary = nullptr);
    // The progress window for the latest job, and the job it shows. Progress for an earlier job is dropped.
    std::unique_ptr<WebViewWindow> progressWindow;
    // The latest progress the window shows, kept so a page that's loaded again can show it too.
    Json progressState;
    void showProgress(const Json& progress);
    std::uint64_t progressJob = 0;
    std::shared_ptr<std::atomic<bool>> progressCancel;
    // Set by the progress window's Continue, for a suspended start that's waiting to resume the game.
    std::shared_ptr<std::atomic<bool>> launchContinue;

    // GW Launcher's own update: the newest release, when it's newer than this build. Defined in AppUpdate.cpp.
    std::optional<gwl::LauncherRelease> availableUpdate;
    // Read once per run, and the install part read again after forgetInstallState.
    std::optional<Json> fixedState_;
    std::optional<Json> installState_;
    // Asks GitHub at startup whether a newer launcher is out. Shows the update icon, and the prompt when the setting asks.
    void checkLauncherUpdate();
    // Asks whether to update to the release. Update installs it, then this launcher restarts.
    void openLauncherUpdatePrompt(const gwl::LauncherRelease& release);
    // The update flow the launcher and the mod list share. done gets whether the file was updated, false when the offer was declined.
    void offerUpdate(const UpdateOffer& offer, std::function<void(bool updated)> done);
    // Starts a fresh launcher at the executable this one started from, with the same arguments, then closes this one.
    void restart();
    // The arguments the launcher was started with, which a restarted launcher is started with too.
    std::vector<std::string> launchArguments;
    // Read at startup, since an update renames the running file and restart needs where the launcher was started from.
    std::filesystem::path executable;
    // Destroyed before other state, so queued reload completions cannot touch a shutting-down app.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

// The handlers every window answers, for the calls the page makes from any of its windows.
void installCommonHandlers(MessageHandler& handler, AppState& app);

// GWL_DEV_URL loads the page from the Vite dev server, so edits show without a rebuild. Any build honours it.
std::string developmentUrl();

// The icon for a row: the Steam icon for Steam accounts, and the helmet for the rest, as data URLs.
const std::string& helmetIcon();
// The fallback image used for an account and its launch window.
std::string accountIconUrl(const gwl::Account& account);
const std::string& steamIcon();

void logRequest(const char* method);

}  // namespace launcher
