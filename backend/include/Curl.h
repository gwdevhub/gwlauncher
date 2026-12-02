// Every request the launcher makes with curl. A text response can be kept for ten minutes, so the same request isn't sent again;
// a request can skip that cache, and a download to a file is never kept.

#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gwl {

struct CurlRequest {
    std::string url;
    // The caller's operation, included in request and cache errors.
    std::string errorContext;
    // Extra curl options, such as headers or a timeout. curl always runs with -sfL, so an HTTP error counts as a failure.
    std::vector<std::string> options;
    // When set, the body is written to this file and the request returns an empty string. Such a response is never kept.
    std::optional<std::filesystem::path> output;
    // How long a kept response is reused for. Zero sends every request and keeps none. Ten minutes by default.
    std::chrono::seconds cacheFor = std::chrono::minutes(10);
    // A response is kept only when this accepts it. Null accepts every response.
    std::function<bool(const std::string&)> valid;
};

// Returns the body; failures throw with the request URL and the failed operation.
std::string curlFetch(const CurlRequest& request);

}  // namespace gwl
