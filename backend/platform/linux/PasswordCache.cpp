#include "PasswordCache.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

#include "utils/Files.h"
#include "utils/Strings.h"

namespace gwl {

namespace {

// The Rust launcher's file, in its working folder.
const char* const kRememberedFile = "remembered-password";

}  // namespace

std::optional<PasswordHash> rememberedPassword() {
    const auto raw = readFileBytes(kRememberedFile);
    if (!raw) {
        return std::nullopt;
    }
    const std::string text = textOf(*raw);
    const auto bytes = base64Decode(text);
    if (!bytes || bytes->size() != std::tuple_size_v<PasswordHash>) {
        return std::nullopt;
    }
    PasswordHash hash{};
    std::copy(bytes->begin(), bytes->end(), hash.begin());
    return hash;
}

void rememberPassword(const PasswordHash& password) {
    // Stage in an owner-only sibling so a failed update leaves the previous cache untouched.
    std::string staged = std::string(kRememberedFile) + ".XXXXXX";
    const int fd = mkstemp(staged.data());
    if (fd < 0) {
        throw std::system_error(errno, std::generic_category(), "Could not create a temporary remembered-password file");
    }
    struct Cleanup {
        std::string path;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } cleanup{staged};
    if (close(fd) != 0) {
        throw std::system_error(errno, std::generic_category(), "Could not close the temporary remembered-password file");
    }
    const std::string text = base64Encode(Bytes(password.begin(), password.end()));
    if (!writeFileBytes(staged, bytesOf(text))) {
        throw std::runtime_error("Could not write and size-verify the remembered password");
    }
    std::filesystem::rename(staged, kRememberedFile);
}

void forgetPassword() {
    std::error_code error;
    std::filesystem::remove(kRememberedFile, error);
}

}  // namespace gwl
