#include "Desktop.h"
#include "AccountEditWindow.h"

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "Accounts.h"
#include "ModFiles.h"
#include "ModVersions.h"
#include "utils/Files.h"

namespace launcher {

namespace {

// The shared update flow's offer for a mod in the list. The download is renamed over the file it replaces.
UpdateOffer modUpdateOffer(const gwl::ModVersion& version) {
    const std::string name = version.fileName;
    UpdateOffer offer;
    offer.promptTitle = name + " update";
    offer.message = name + " " + version.tag + " is available.";
    offer.notes = version.notes;
    offer.releaseUrl = version.releaseUrl;
    offer.asset = version.asset;
    offer.title = (version.installed ? "Updating " : "Installing ") + name;
    offer.heading = "Downloading " + name;
    offer.failure = name + " couldn't be updated";
    offer.target = gwl::pathFromUtf8(version.path);
    const std::filesystem::path target = offer.target;
    offer.install = [target, name](const std::filesystem::path& staged) {
        std::error_code error;
        std::filesystem::rename(staged, target, error);
        if (error) {
            throw std::runtime_error(name + " couldn't be replaced: " + error.message());
        }
    };
    return offer;
}

}  // namespace

AccountEditWindow::AccountEditWindow(AppState& app, Json args)
    : LauncherWindow(WindowOptions{.title = "Account", .width = 520, .height = 420}), app_(app), args_(std::move(args)) {
    installCommonHandlers(handler(), app_);
    installHandlers();
}

std::string AccountEditWindow::html() const {
    return app_.pageHtml();
}

std::string AccountEditWindow::devUrl() const {
    return developmentUrl();
}

void AccountEditWindow::installHandlers() {
    auto& handler = this->handler();

    handler.on("window", [this](WebViewWindow&, const Json&, const Reply& reply) {
        logRequest("window");
        reply.result(Json{{"view", "editor"}, {"args", args_}});
    });
    handler.on("draft", [this](WebViewWindow&, const Json& args, const Reply& reply) {
        logRequest("draft");
        const gwl::Account* account = nullptr;
        if (args.at(0).is_number_unsigned() && args.at(0).get<std::size_t>() < app_.accounts.size()) {
            account = &app_.accounts[args.at(0).get<std::size_t>()];
        }
        reply.result(account ? account->draft() : gwl::Account::newDraft(gwl::defaultInstall().value_or("")));
    });
    handler.on("save", [this](WebViewWindow&, const Json& args, const Reply& reply) {
        logRequest("save");
        auto result = gwl::Account::fromDraft(args.at(1));
        if (auto* errors = std::get_if<std::vector<gwl::FieldError>>(&result)) {
            reply.result(gwl::failureJson(*errors));
            return;
        }
        std::optional<std::size_t> index;
        if (args.at(0).is_number_unsigned()) {
            index = args.at(0).get<std::size_t>();
        }
        gwl::Account account = std::get<gwl::Account>(std::move(result));
        reply.result(app_.changeAccounts([&] { gwl::putAccount(app_.accounts, index, account); }));
    });
    // The newest release of each file in the mod list that has one, checked on a worker, as the list shows which can be updated.
    handler.on("modUpdates", [this](WebViewWindow&, const Json& args, const Reply& reply) {
        logRequest("modUpdates");
        const auto paths = args.at(0).get<std::vector<std::string>>();
        app_.workers.submit([paths] { return gwl::checkModVersions(paths); }, [reply](std::vector<gwl::ModVersion> versions) {
            runOnUiThread([reply, versions] { reply.result(gwl::modVersionsJson(versions)); });
        });
    });
    // Updates the mod at the path through the shared update flow. The reply is whether the file was updated.
    handler.on("updateMod", [this](WebViewWindow&, const Json& args, const Reply& reply) {
        logRequest("updateMod");
        const std::string path = args.at(0).get<std::string>();
        app_.workers.submit([path] { return gwl::checkModVersions({path}); }, [this, reply](std::vector<gwl::ModVersion> versions) {
            runOnUiThread([this, reply, versions] {
                if (versions.empty() || !versions.front().needsUpdate) {
                    reply.result(Json(false));
                    return;
                }
                app_.offerUpdate(modUpdateOffer(versions.front()), [reply](bool updated) { reply.result(Json(updated)); });
            });
        });
    });
    // The gMod.dll row the editor shows for the draft, or null when no texmod needs one.
    handler.on("gmodRow", [](WebViewWindow&, const Json& args, const Reply& reply) {
        logRequest("gmodRow");
        const auto row = gwl::gmodRowFor(args.at(0), std::filesystem::current_path());
        reply.result(row ? *row : Json(nullptr));
    });
}

// The editor's window is opened from the list, or from another editor. Opening one that's already open shows it.
void AppState::openEditor(const std::string& key, const Json& args) {
    auto found = editors.find(key);
    if (found != editors.end()) {
        found->second->present();
        return;
    }
    auto editor = std::make_unique<AccountEditWindow>(*this, args);
    editor->open();
    editors.emplace(key, std::move(editor));
}

}  // namespace launcher
