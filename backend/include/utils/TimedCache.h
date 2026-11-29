// A value fetched at most once per lifetime. A failed fetch isn't kept, so the next get asks again.

#pragma once

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>

namespace gwl {

template <typename T>
class TimedCache {
public:
    explicit TimedCache(std::chrono::steady_clock::duration lifetime) : lifetime_(lifetime) {}

    // The lock is held while fetch runs, so concurrent misses make one request.
    T get(const std::function<T()>& fetch) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (value_ && now - stamped_ < lifetime_) {
            return *value_;
        }
        value_ = fetch();
        stamped_ = now;
        return *value_;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        value_.reset();
    }

private:
    std::chrono::steady_clock::duration lifetime_;
    std::mutex mutex_;
    std::optional<T> value_;
    std::chrono::steady_clock::time_point stamped_;
};

}  // namespace gwl
