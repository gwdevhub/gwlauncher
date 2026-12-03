// The ArenaNet file server: file details and downloads for any file id. A port of the Rust launcher's gw_net, which follows the C#
// GuildwarsClient, GuildwarsFileStream and GuildwarsExeDownloader.
//
// This module needs only the C++ standard library and the platform's sockets. It has no dependency on the launcher's other code, so
// it can be copied into another project as it is. Connections, decompression and the CRC check are internal. A job checks the file on
// disk against the server's details on its own connection, and downloads and writes it only when it is missing or out of date.
//
// This file is kept identical in gwdevhub_gwlauncher and gwtts. Change it in both places.
//
// Licensed under the GNU GPL v3; see LICENSE.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace gwnet {

// The message a download reports when its cancel flag is set. It has the same text as the launcher's kCancelledMessage.
inline constexpr const char* kGwNetCancelledMessage = "cancelled";

// Called on a worker thread after each chunk, with the bytes received so far and the total. context is the pointer the caller passed
// in. Must not throw.
using GwProgressCallback = void (*)(void* context, std::size_t received, std::size_t total);

// The file details the server sends for a file: its id, sizes and checksum.
struct GwFileInfo {
    std::int32_t fileId = 0;
    std::int32_t sizeDecompressed = 0;
    std::int32_t sizeCompressed = 0;
    std::int32_t crc = 0;
};

// What a job does with its file. Ensure brings the file up to date, downloading it when the path doesn't hold the current version.
// CheckOnly only reports whether the path holds the current version, and never downloads or writes.
enum class GwMode {
    Ensure,
    CheckOnly,
};

// What a job found or did. Downloaded means the file was fetched, checked and written. Current means the path already held the current
// version, and nothing was written. Outdated is only reported in CheckOnly mode, and means the path doesn't hold the current version.
enum class GwOutcome {
    Downloaded,
    Current,
    Outdated,
};

// Called on a worker thread when a job ends. error is empty on success, and then outcome says what happened. On failure error says why
// and outcome is meaningless. context is the pointer the caller passed in. Must not throw: an exception on a worker thread ends the
// program.
using GwDoneCallback = void (*)(void* context, const GwFileInfo& info, GwOutcome outcome, const std::string& error);

// The ids the file server reports in its greeting: the latest Gw.exe and the asset manifest.
struct GwRevision {
    std::int32_t exe = 0;
    std::int32_t manifest = 0;
};

// The revision file server number server (1 to 12, for file1 to file12.arenanetworks.com) reports. Asks that one server only, so a
// caller can compare several. Throws std::runtime_error when that server doesn't answer.
GwRevision gwRevisionFromServer(int server);

// The details of any file id, from the first file server that answers. Throws std::runtime_error when no server answers or the
// server doesn't have the file.
GwFileInfo gwFileDetails(std::int32_t fileId);

// The details of the latest Gw.exe. Throws std::runtime_error when no file server can be reached or none answers.
GwFileInfo latestGwInfo();

// The same details, asked of the file servers at most once in a few minutes, so a round of checks over many accounts makes one request.
// A failed request isn't kept, so the next call asks again. Throws like latestGwInfo.
GwFileInfo cachedLatestGwInfo();

// Forgets the cached answer, so the next cachedLatestGwInfo asks the file servers again.
void clearCachedLatestGwInfo();

// Queues a job for file fileId at path. A pool of 16 worker threads, started on first use, serves the queue. Each job opens its own
// connection, closes it when done, and the workers start on different file servers. The job asks the server for the file's details,
// then compares the file at path with them. In Ensure mode it downloads, verifies and writes the file only when the comparison fails.
// progress may be nullptr. done is required. context is passed to both callbacks. cancel, when given, stops the job between chunks;
// it then reports kGwNetCancelledMessage as its error and writes nothing.
void downloadFile(std::int32_t fileId, const std::filesystem::path& path, GwMode mode, GwProgressCallback progress, GwDoneCallback done,
                  void* context, std::shared_ptr<std::atomic<bool>> cancel = nullptr);

// The same as downloadFile, for the latest Gw.exe. The job asks the server for the latest id itself, so no separate lookup is needed.
void downloadLatest(const std::filesystem::path& path, GwMode mode, GwProgressCallback progress, GwDoneCallback done, void* context,
                    std::shared_ptr<std::atomic<bool>> cancel = nullptr);

// The CRC the file server sends for a file: the CRC-32 of its decompressed contents, continued over the file id's four bytes.
std::uint32_t gwFileCrc(std::span<const std::uint8_t> decompressed, std::int32_t fileId);

// True when the file on disk has the size and CRC that expected describes. Those are the decompressed file's, so the path must hold the
// file as the launcher saves it, decompressed. Reads the whole file and makes no network call. False when the file is missing or unreadable.
bool gwFileMatches(const std::filesystem::path& path, const GwFileInfo& expected);

// True when the file at path is the server's current version of file fileId, for any file id. It is a CheckOnly job, and blocks until
// that job ends. Throws std::runtime_error when no file server answers or the server doesn't have the file.
bool gwFileIsCurrent(const std::filesystem::path& path, std::int32_t fileId);

}  // namespace gwnet
