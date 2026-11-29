#include "Curl.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>

#include "Messages.h"
#include "Process.h"
#include "utils/Files.h"
#include "utils/Strings.h"

namespace gwl {

namespace fs = std::filesystem;

namespace {

// A kept response: its body, when it was fetched, and the validators the server sent with it.
struct CachedEntry {
    std::string body;
    std::int64_t fetched = 0;
    std::string etag;
    std::string lastModified;
};

// The status and validators of the last response in a header dump. A redirect gives several, and only the last one is the answer.
struct Response {
    int status = 0;
    std::string etag;
    std::string lastModified;
};

// Guards the cache. Held only while the cache is read or written, not while curl runs.
std::mutex cacheMutex;
// Responses by request, as an object of {"fetched", "body", "lifetime", and "etag" or "last_modified" when the server sent one}.
// Read from the file once, then kept in memory.
Json responseCache;
bool responseCacheLoaded = false;
std::atomic<std::uint64_t> tempCounter{0};

fs::path responseCachePath() {
    return fs::temp_directory_path() / "gwl-curl-cache.json";
}

std::int64_t nowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// Whether a timestamp is younger than the lifetime. A timestamp in the future is treated as stale.
bool isFresh(std::int64_t fetched, std::int64_t lifetime) {
    const std::int64_t now = nowSeconds();
    return now >= fetched && now - fetched < lifetime;
}

// The request's key: its options and its URL. Validators are sent outside the key, so a changed validator is the same request.
std::string requestKey(const CurlRequest& request) {
    std::string key;
    for (const std::string& option : request.options) {
        key += option + "\n";
    }
    return key + request.url;
}

// The caller holds cacheMutex.
void loadResponseCache() {
    if (responseCacheLoaded) {
        return;
    }
    responseCacheLoaded = true;
    const Json loaded = Json::parse(textOf(readFileBytes(responseCachePath()).value_or(Bytes())), nullptr, false);
    responseCache = loaded.is_object() ? loaded : Json::object();
}

// The key's entry, fresh or not, when it's readable. The caller holds cacheMutex.
std::optional<CachedEntry> entryFor(const std::string& key) {
    loadResponseCache();
    if (!responseCache.contains(key)) {
        return std::nullopt;
    }
    const Json& json = responseCache[key];
    if (!json.contains("fetched") || !json.contains("body") || !json["fetched"].is_number_integer() || !json["body"].is_string()) {
        return std::nullopt;
    }
    CachedEntry entry;
    entry.body = json["body"].get<std::string>();
    entry.fetched = json["fetched"].get<std::int64_t>();
    if (json.contains("etag") && json["etag"].is_string()) {
        entry.etag = json["etag"].get<std::string>();
    }
    if (json.contains("last_modified") && json["last_modified"].is_string()) {
        entry.lastModified = json["last_modified"].get<std::string>();
    }
    return entry;
}

// Stores the entry under the key with its lifetime, drops the entries that have expired, and writes the cache. An entry with a
// validator is kept after it expires, so it can still be revalidated. The caller holds cacheMutex.
void keepEntry(const std::string& key, const CachedEntry& entry, std::int64_t lifetime) {
    loadResponseCache();
    Json json{{"fetched", entry.fetched}, {"body", entry.body}, {"lifetime", lifetime}};
    if (!entry.etag.empty()) {
        json["etag"] = entry.etag;
    }
    if (!entry.lastModified.empty()) {
        json["last_modified"] = entry.lastModified;
    }
    responseCache[key] = json;
    for (auto it = responseCache.begin(); it != responseCache.end();) {
        const bool validated = it->contains("etag") || it->contains("last_modified");
        if (validated || isFresh(it->value("fetched", std::int64_t(0)), it->value("lifetime", std::int64_t(0)))) {
            ++it;
        } else {
            it = responseCache.erase(it);
        }
    }
    std::ofstream out(responseCachePath(), std::ios::binary | std::ios::trunc);
    out << responseCache.dump();
}

Response parseHeaders(const std::string& text) {
    Response response;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.rfind("HTTP/", 0) == 0) {
            response = Response{};
            const auto space = line.find(' ');
            if (space != std::string::npos) {
                response.status = std::atoi(line.c_str() + space + 1);
            }
            continue;
        }
        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        const std::string name = lowerCase(line.substr(0, colon));
        std::string value = line.substr(colon + 1);
        const auto start = value.find_first_not_of(" \t");
        value = start == std::string::npos ? std::string() : value.substr(start);
        if (name == "etag") {
            response.etag = value;
        } else if (name == "last-modified") {
            response.lastModified = value;
        }
    }
    return response;
}

}  // namespace

std::optional<std::string> curlFetch(const CurlRequest& request) {
    // Only a text response to a request with a cache time is kept. A download to a file is never kept.
    const std::int64_t lifetime = request.cacheFor.count();
    const bool cached = lifetime > 0 && !request.output;
    std::string key;
    std::optional<CachedEntry> stored;
    if (cached) {
        key = requestKey(request);
        std::lock_guard<std::mutex> lock(cacheMutex);
        stored = entryFor(key);
        if (stored && isFresh(stored->fetched, lifetime)) {
            return stored->body;
        }
    }

    const std::string id = std::to_string(tempCounter++);
    const fs::path dest = request.output ? *request.output : fs::temp_directory_path() / ("gwl-curl-" + id + ".tmp");
    const fs::path headers = fs::temp_directory_path() / ("gwl-curl-" + id + ".headers");
    std::vector<std::string> argv{"curl", "-sfL"};
    argv.insert(argv.end(), request.options.begin(), request.options.end());
    if (cached) {
        // A stale entry is revalidated: the server answers 304 when the validators still match, and the body isn't sent again.
        if (stored && !stored->etag.empty()) {
            argv.insert(argv.end(), {"-H", "If-None-Match: " + stored->etag});
        }
        if (stored && !stored->lastModified.empty()) {
            argv.insert(argv.end(), {"-H", "If-Modified-Since: " + stored->lastModified});
        }
        argv.insert(argv.end(), {"-D", pathToUtf8(headers)});
    }
    argv.insert(argv.end(), {"-o", pathToUtf8(dest), request.url});
    const int exitCode = runProgram(argv);
    const Response response = cached ? parseHeaders(textOf(readFileBytes(headers).value_or(Bytes()))) : Response{};
    std::error_code error;
    fs::remove(headers, error);
    if (exitCode != 0) {
        fs::remove(dest, error);
        return std::nullopt;
    }
    if (request.output) {
        return std::string();
    }

    const std::string body = textOf(readFileBytes(dest).value_or(Bytes()));
    fs::remove(dest, error);
    if (cached && response.status == 304 && stored) {
        std::lock_guard<std::mutex> lock(cacheMutex);
        stored->fetched = nowSeconds();
        keepEntry(key, *stored, lifetime);
        return stored->body;
    }
    if (cached && (!request.valid || request.valid(body))) {
        const CachedEntry entry{body, nowSeconds(), response.etag, response.lastModified};
        std::lock_guard<std::mutex> lock(cacheMutex);
        keepEntry(key, entry, lifetime);
    }
    return body;
}

}  // namespace gwl
