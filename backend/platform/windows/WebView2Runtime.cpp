#include <windows.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>

#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Desktop.h"
#include "Shell.h"
#include "StartupWatch.h"
#include "WebView2Runtime.h"
#include "WebViewWindow.h"
#include "utils/Files.h"
#include "utils/Strings.h"

namespace gwl {
namespace {

namespace fs = std::filesystem;
constexpr const char* kDownload = "https://go.microsoft.com/fwlink/p/?LinkId=2124703";

std::string systemError(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                       nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string text = length ? toUtf8(buffer) : "No Windows error description is available.";
    LocalFree(buffer);
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n')) text.pop_back();
    return text;
}

std::string hresultDetail(HRESULT result) {
    char code[32];
    std::snprintf(code, sizeof(code), "HRESULT 0x%08lX", static_cast<unsigned long>(result));
    const DWORD messageCode = HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result) : static_cast<DWORD>(result);
    return std::string(code) + ": " + systemError(messageCode);
}

std::wstring environmentValue(const wchar_t* name) {
    const DWORD length = GetEnvironmentVariableW(name, nullptr, 0);
    if (!length) return {};
    std::wstring value(length, L'\0');
    const DWORD read = GetEnvironmentVariableW(name, value.data(), length);
    if (!read || read >= length) return {};
    value.resize(read);
    return value;
}

std::wstring registryValue(HKEY root, const std::wstring& key, const std::wstring& name, DWORD flags = 0) {
    DWORD size = 0;
    if (RegGetValueW(root, key.c_str(), name.c_str(), RRF_RT_REG_SZ | flags, nullptr, nullptr, &size) != ERROR_SUCCESS) return {};
    std::wstring value(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, key.c_str(), name.c_str(), RRF_RT_REG_SZ | flags, nullptr, value.data(), &size) != ERROR_SUCCESS) return {};
    value.resize(size / sizeof(wchar_t));
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return value;
}

struct Override {
    std::wstring value;
    std::string source;
};

std::optional<Override> runtimeOverride(const wchar_t* variable, const wchar_t* policy) {
    if (auto value = environmentValue(variable); !value.empty()) return Override{value, toUtf8(variable)};
    std::vector<std::wstring> appIds;
    PWSTR appId = nullptr;
    if (SUCCEEDED(GetCurrentProcessExplicitAppUserModelID(&appId))) {
        appIds.emplace_back(appId);
        CoTaskMemFree(appId);
    }
    wchar_t executable[32768] = {};
    const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
    if (length && length < 32768) appIds.push_back(fs::path(executable).filename().wstring());
    if (std::wstring(policy) != L"UserDataFolder") appIds.emplace_back(L"*");
    const std::wstring key = std::wstring(L"Software\\Policies\\Microsoft\\Edge\\WebView2\\") + policy;
    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        for (const auto& id : appIds) {
            if (auto value = registryValue(root, key, id); !value.empty()) {
                return Override{value, std::string(root == HKEY_LOCAL_MACHINE ? "HKLM\\" : "HKCU\\") + toUtf8(key.c_str()) + " [" + toUtf8(id.c_str()) + "]"};
            }
        }
    }
    return std::nullopt;
}

std::string overrideDetails() {
    std::string details;
    for (const auto& [variable, policy] : {std::pair{L"WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", L"BrowserExecutableFolder"},
                                         {L"WEBVIEW2_USER_DATA_FOLDER", L"UserDataFolder"},
                                         {L"WEBVIEW2_CHANNEL_SEARCH_KIND", L"ChannelSearchKind"},
                                         {L"WEBVIEW2_RELEASE_CHANNELS", L"ReleaseChannels"},
                                         {L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", L"AdditionalBrowserArguments"}}) {
        if (const auto setting = runtimeOverride(variable, policy)) {
            details += "\n" + setting->source + " = " + toUtf8(setting->value.c_str());
        }
    }
    if (!details.empty()) details = "\n\nWebView2 overrides were found. Check these settings for stale paths or restrictive values:" + details;
    return details;
}

fs::path profileFolder() {
    if (const auto setting = runtimeOverride(L"WEBVIEW2_USER_DATA_FOLDER", L"UserDataFolder")) {
        const fs::path folder(setting->value);
        return folder.is_relative() ? launcherFolder() / folder : folder;
    }
    return webViewDataFolder();
}

void validateProfileFolder() {
    const auto folder = profileFolder();
    std::error_code error;
    fs::create_directories(folder, error);
    if (error) {
        throw std::runtime_error("WebView2's profile directory couldn't be created: " + pathToUtf8(folder) + "\n" + error.message() +
                                 "\nCheck folder permissions, available disk space, and whether a file occupies that path." + overrideDetails());
    }
}

std::optional<fs::path> knownFolder(REFKNOWNFOLDERID id) {
    PWSTR text = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &text))) return std::nullopt;
    fs::path path(text);
    CoTaskMemFree(text);
    return path;
}

// Files and registration are diagnostic evidence, not a reason to bypass the loader's selection and update rules.
std::string installedRuntimeEvidence() {
    const std::wstring key = L"Software\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    std::string details;
    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        for (const DWORD view : {RRF_SUBKEY_WOW6432KEY, RRF_SUBKEY_WOW6464KEY}) {
            const auto version = registryValue(root, key, L"pv", view);
            if (!version.empty() && version != L"0.0.0.0") {
                details += std::string("\n") + (root == HKEY_LOCAL_MACHINE ? "Machine" : "Current user") +
                           " runtime registration: " + toUtf8(version.c_str());
                break;
            }
        }
    }
    for (const auto* id : {&FOLDERID_ProgramFilesX86, &FOLDERID_ProgramFiles, &FOLDERID_LocalAppData}) {
        const auto folder = knownFolder(*id);
        if (!folder) continue;
        std::error_code error;
        fs::directory_iterator entry(*folder / "Microsoft" / "EdgeWebView" / "Application", error), end;
        while (!error && entry != end) {
            const auto browser = entry->path() / "msedgewebview2.exe";
            if (fs::is_regular_file(browser, error)) {
                details += "\nRuntime files found at: " + pathToUtf8(browser);
                break;
            }
            entry.increment(error);
        }
    }
    return details;
}

std::string initializationAdvice(HRESULT result) {
    if (result == E_ACCESSDENIED) return "WebView2 was denied access. Check permissions on its profile folder and whether security software blocked the browser process.";
    if (result == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) || result == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
        return "WebView2 couldn't create its profile directory because a file already occupies that path. Move that file and retry.";
    }
    if (result == HRESULT_FROM_WIN32(ERROR_DISK_FULL)) return "WebView2 ran out of disk space or reached its retained-runtime-version limit. Free disk space and close WebView2 applications so updates can finish.";
    if (result == HRESULT_FROM_WIN32(ERROR_INVALID_STATE)) return "Another WebView2 process is using this profile with different options. Close GW Launcher instances and retry; check any WebView2 overrides.";
    if (result == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)) return "The configured runtime isn't supported. BrowserExecutableFolder must point to a compatible WebView2 runtime, not the regular Edge Application folder.";
    if (result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || result == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND) ||
        result == HRESULT_FROM_WIN32(ERROR_PRODUCT_UNINSTALLED)) return "The selected WebView2 runtime couldn't be found. Check overrides, then repair or reinstall the Evergreen WebView2 Runtime for this Windows user or for all users.";
    if (result == HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT)) return "A WebView2 executable or DLL has an incompatible architecture or is damaged. Repair the WebView2 Runtime.";
    if (result == CO_E_NOTINITIALIZED || result == RPC_E_CHANGED_MODE) return "Windows COM initialization failed for the interface thread. Please report this error with your GW Launcher version.";
    return "WebView2 couldn't initialize. Check security software for a blocked msedgewebview2.exe and repair the runtime. If the problem persists, close GW Launcher and rename its profile folder to keep a backup before retrying.";
}

}  // namespace

void installWebView2Loader() {
    const HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10));
    const HGLOBAL loaded = resource ? LoadResource(nullptr, resource) : nullptr;
    const auto* data = static_cast<const unsigned char*>(loaded ? LockResource(loaded) : nullptr);
    const DWORD size = resource ? SizeofResource(nullptr, resource) : 0;
    if (!data || !size) throw std::runtime_error("GW Launcher's embedded WebView2 loader is missing or empty. Download a fresh copy of GW Launcher.");
    const Bytes expected(data, data + size);
    const auto matches = [&expected](const fs::path& path) {
        const auto actual = readFileBytes(path);
        return actual && *actual == expected;
    };
    const auto target = launcherFolder() / "WebView2Loader.dll";
    if (matches(target)) return;
    const auto staged = launcherFolder() / "WebView2Loader.dll.new";
    std::string reason;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::ofstream file(staged, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(data), size);
        file.close();
        if (!file) {
            reason = "Writing or closing the staged DLL failed: " + pathToUtf8(staged);
            continue;
        }
        if (!matches(staged)) {
            reason = "The staged DLL didn't read back as written: " + pathToUtf8(staged);
            continue;
        }
        std::error_code error;
        fs::rename(staged, target, error);
        if (error) {
            reason = "Replacing the DLL failed: " + error.message();
            continue;
        }
        if (matches(target)) return;
        reason = "The installed DLL didn't read back as written";
    }
    std::error_code ignored;
    fs::remove(staged, ignored);
    throw std::runtime_error("Couldn't install and verify " + pathToUtf8(target) + ".\n" + reason +
                             "\nClose other GW Launcher instances, check that its folder is writable, and check security software for a blocked or quarantined DLL.");
}

void requireWebView2Runtime() {
    const auto path = launcherFolder() / "WebView2Loader.dll";
    const HMODULE loader = LoadLibraryW(path.c_str());
    if (!loader) {
        const DWORD code = GetLastError();
        std::string advice = "Check security software for a blocked or quarantined DLL.";
        if (code == ERROR_MOD_NOT_FOUND || code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) advice = "The DLL or one of its dependencies is missing. Check security software and download a fresh copy of GW Launcher.";
        else if (code == ERROR_BAD_EXE_FORMAT) advice = "The DLL has an incompatible architecture or is damaged. Download a fresh copy of GW Launcher.";
        else if (code == ERROR_ACCESS_DENIED) advice = "Windows denied access to the DLL. Check file permissions and security software.";
        throw std::runtime_error("Windows couldn't load " + pathToUtf8(path) + " (Windows error " + std::to_string(code) + "): " + systemError(code) + "\n" + advice);
    }
    using VersionFn = HRESULT(WINAPI*)(LPCWSTR, LPWSTR*);
    const auto version = reinterpret_cast<VersionFn>(GetProcAddress(loader, "GetAvailableCoreWebView2BrowserVersionString"));
    const auto create = GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions");
    if (!version || !create) {
        FreeLibrary(loader);
        const std::string name = !version ? "GetAvailableCoreWebView2BrowserVersionString" : "CreateCoreWebView2EnvironmentWithOptions";
        throw std::runtime_error("The WebView2 loader is missing " + name + ": " + pathToUtf8(path) + ". Download a fresh copy of GW Launcher.");
    }
    LPWSTR text = nullptr;
    const HRESULT result = version(nullptr, &text);
    const bool found = SUCCEEDED(result) && text && *text;
    CoTaskMemFree(text);
    FreeLibrary(loader);
    if (found) {
        validateProfileFolder();
        return;
    }
    const auto overrides = overrideDetails();
    const auto evidence = installedRuntimeEvidence();
    std::string message = "GW Launcher couldn't discover a compatible WebView2 runtime for this Windows user.\n" + hresultDetail(result);
    if (SUCCEEDED(result)) message += "\nThe loader returned success without a version string; its installation may be damaged.";
    else if (!overrides.empty()) message += "\nA WebView2 override may be preventing discovery. Correct stale settings or ask your administrator to check the policy.";
    else if (!evidence.empty()) message += "\nRuntime registration or files exist, but the loader couldn't use them. Repair or reinstall the Evergreen WebView2 Runtime.";
    else if (result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
        message += "\nInstall the Evergreen WebView2 Runtime for this Windows user or for all users. An installation belonging only to another account isn't available here. Having Edge installed alone doesn't guarantee WebView2 is available.";
        pauseStartupMonitoring(true);
        offerLink(message + "\n\nOpening the download link doesn't install the runtime; run the downloaded installer, then restart GW Launcher.", kDownload);
        pauseStartupMonitoring(false);
        throw RuntimeMissingError(message);
    } else message += "\nDiscovery failed; this does not establish that the runtime is missing. Check permissions and security software, then repair the runtime if necessary.";
    throw std::runtime_error(message + evidence + overrides);
}

std::string describeWebView2Failure(const std::string& message) {
    const bool processFailed = message == "The web view stopped working.";
    if (message.find("WebView2") == std::string::npos && !processFailed) return message;
    const auto start = message.find("(HRESULT 0x");
    if (start == std::string::npos) {
        if (processFailed || message.find("returned no environment") != std::string::npos || message.find("returned no controller") != std::string::npos) {
            return "The WebView2 browser process stopped or failed to initialize. Discovery of the runtime succeeded, but its interface couldn't be created.\n" +
                   initializationAdvice(E_FAIL) + "\nWebView2 profile folder: " + pathToUtf8(profileFolder()) + overrideDetails();
        }
        return message;
    }
    unsigned long code = 0;
    const char* first = message.data() + start + 11;
    const auto parsed = std::from_chars(first, message.data() + message.size(), code, 16);
    if (parsed.ec != std::errc{} || parsed.ptr == first) return message;
    const auto result = static_cast<HRESULT>(code);
    return message + "\n\n" + hresultDetail(result) + "\n" + initializationAdvice(result) +
           "\nWebView2 profile folder: " + pathToUtf8(profileFolder()) + overrideDetails();
}

}  // namespace gwl
