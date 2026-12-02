// An active mod's file isn't where the account says. It blocks the launch, since the game would run without the mod. The fix is to
// amend the account, so the issue offers to edit it.

#include <filesystem>

#include "Issue.h"
#include "Launch.h"
#include "ModFiles.h"
#include "utils/Files.h"
#include "Launch.h"

namespace gwl {

namespace {

class ModMissingIssue : public Issue {
public:
    explicit ModMissingIssue(std::string fileName) : name_(pathToUtf8(pathFromUtf8(fileName).filename())) {}

    int severity() const override { return kBlocking; }
    std::string message() const override { return name_ + " was not found."; }
    void describe(Json& json) const override { json["canEditAccount"] = true; }

private:
    std::string name_;
};

}  // namespace

std::vector<std::unique_ptr<Issue>> checkModsMissing(const Account& account) {
    std::vector<std::unique_ptr<Issue>> missing;
    for (const Mod& mod : account.mods) {
        if (!mod.active) {
            continue;
        }
        if (!modFileExists(mod.fileName)) {
            missing.push_back(std::make_unique<ModMissingIssue>(mod.fileName));
        }
    }
    return missing;
}

}  // namespace gwl
