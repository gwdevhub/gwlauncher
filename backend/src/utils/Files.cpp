#include "utils/Files.h"

#include <chrono>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>

namespace gwl {

std::filesystem::path pathFromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::optional<Bytes> readFileBytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    return Bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

bool writeFile(const std::filesystem::path& path, std::uintmax_t size, const std::function<bool(std::ostream&)>& write) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    const bool written = write(file);
    file.close();
    std::error_code error;
    const auto actual = std::filesystem::file_size(path, error);
    return written && file && !error && actual == size;
}

bool tryWriteFileBytes(const std::filesystem::path& path, const Bytes& bytes) {
    return writeFile(path, bytes.size(), [&bytes](std::ostream& file) {
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(file);
    });
}

void writeFileBytes(const std::filesystem::path& path, const Bytes& bytes) {
    if (!tryWriteFileBytes(path, bytes)) {
        throw std::runtime_error("Could not write and size-verify " + pathToUtf8(path));
    }
}

void copyFile(const std::filesystem::path& source, const std::filesystem::path& target) {
    std::error_code error;
    if (std::filesystem::equivalent(source, target, error)) return;
    error.clear();
    const auto size = std::filesystem::file_size(source, error);
    std::ifstream input(source, std::ios::binary);
    const bool copied = !error && input && writeFile(target, size, [&input, size](std::ostream& file) {
        if (size) file << input.rdbuf();
        return !input.bad() && file;
    });
    if (!copied) {
        throw std::runtime_error("Could not copy " + pathToUtf8(source) + " to " + pathToUtf8(target));
    }
}

bool isWritableFolder(const std::filesystem::path& folder) {
    std::error_code error;
    std::filesystem::path existing = folder;
    while (!existing.empty() && !std::filesystem::exists(existing, error)) {
        existing = existing.parent_path();
    }
    if (existing.empty() || !std::filesystem::is_directory(existing, error)) {
        return false;
    }
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path probe = existing / (".gwl-write-test-" + std::to_string(stamp));
    const bool written = tryWriteFileBytes(probe, bytesOf("x"));
    std::filesystem::remove(probe, error);
    return written;
}

std::string lowerExtension(const std::filesystem::path& path) {
    return lowerCase(pathToUtf8(path.extension()));
}

}  // namespace gwl
