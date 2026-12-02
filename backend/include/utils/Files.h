// Reading and writing whole files, and the file parts the launcher compares.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <ostream>
#include <optional>
#include <string>

#include "utils/Strings.h"

namespace gwl {

// UI, JSON and process arguments use UTF-8; filesystem operations use native paths.
std::filesystem::path pathFromUtf8(const std::string& text);
std::string pathToUtf8(const std::filesystem::path& path);

// The file's bytes, or nothing when it can't be read.
std::optional<Bytes> readFileBytes(const std::filesystem::path& path);

// Closes the written file and verifies its size on disk before reporting success.
bool writeFile(const std::filesystem::path& path, std::uintmax_t size, const std::function<bool(std::ostream&)>& write);

// These throw when the file isn't on disk at its full size, naming the file. The try variant reports it instead.
void writeFileBytes(const std::filesystem::path& path, const Bytes& bytes);
bool tryWriteFileBytes(const std::filesystem::path& path, const Bytes& bytes);

void copyFile(const std::filesystem::path& source, const std::filesystem::path& target);

// Whether a file can be created in the folder, by writing and removing a probe file. A folder that doesn't exist yet is judged by the
// nearest folder that does, since launching creates it.
bool isWritableFolder(const std::filesystem::path& folder);

// The extension in lower case, with its dot. Empty when the file has none.
std::string lowerExtension(const std::filesystem::path& path);

}  // namespace gwl
