// The ArenaNet file server client. See GwNet.h. The protocol values, timeouts and windowing follow the launcher's earlier
// implementation, which the Rust launcher's gw_net was ported from.
//
// Licensed under the GNU GPL v3; see LICENSE.

#include "GwNet.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace gwnet {

namespace {

constexpr const char* kPort = "6112";
constexpr int kFileServerCount = 12;
constexpr int kConnectTimeoutSeconds = 10;
constexpr int kReceiveTimeoutSeconds = 5;
constexpr std::chrono::minutes kLatestInfoLifetime{5};
constexpr int kDownloadThreads = 16;

// The server streams data after a request, so one request covers a whole window. The next window is requested once the
// current one has arrived. 0x10000 is the largest size ArenaNet accepts; larger requests close the connection.
constexpr std::uint32_t kWindowBytes = 0x10000;

#ifdef _WIN32
using SocketHandle = SOCKET;
using SockLen = int;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
void closeSocket(SocketHandle socket) { closesocket(socket); }
bool connectInProgress() { return WSAGetLastError() == WSAEWOULDBLOCK; }
#else
using SocketHandle = int;
using SockLen = socklen_t;
constexpr SocketHandle kInvalidSocket = -1;
void closeSocket(SocketHandle socket) { close(socket); }
bool connectInProgress() { return errno == EINPROGRESS; }
#endif

void ensureNetworkStarted() {
#ifdef _WIN32
    static const bool started = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!started) {
        throw std::runtime_error("WinSock initialization failed");
    }
#endif
}

void setNonblocking(SocketHandle socket, bool enabled) {
#ifdef _WIN32
    u_long mode = enabled ? 1 : 0;
    ioctlsocket(socket, FIONBIO, &mode);
#else
    const int flags = fcntl(socket, F_GETFL, 0);
    fcntl(socket, F_SETFL, enabled ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK));
#endif
}

void setTimeouts(SocketHandle socket, int seconds) {
#ifdef _WIN32
    DWORD milliseconds = static_cast<DWORD>(seconds * 1000);
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&milliseconds), sizeof(milliseconds));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&milliseconds), sizeof(milliseconds));
#else
    timeval timeout{};
    timeout.tv_sec = seconds;
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
#endif
}

// Starts a non-blocking connect and waits up to seconds for it to finish.
bool connectWithTimeout(SocketHandle socket, const addrinfo* address, int seconds) {
#ifndef _WIN32
    if (socket >= FD_SETSIZE) {
        return false;
    }
#endif
    setNonblocking(socket, true);
    bool connected = false;
    if (::connect(socket, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0) {
        connected = true;
    } else if (connectInProgress()) {
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(socket, &writable);
        timeval timeout{};
        timeout.tv_sec = seconds;
        if (select(static_cast<int>(socket) + 1, nullptr, &writable, nullptr, &timeout) > 0) {
            int error = 0;
            SockLen length = sizeof(error);
            if (getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) == 0) {
                connected = error == 0;
            }
        }
    }
    setNonblocking(socket, false);
    return connected;
}

// Connects to the first address of host that answers, or returns kInvalidSocket when none does.
SocketHandle connectTo(const std::string& host) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(host.c_str(), kPort, &hints, &addresses) != 0) {
        return kInvalidSocket;
    }

    SocketHandle result = kInvalidSocket;
    for (addrinfo* address = addresses; address && result == kInvalidSocket; address = address->ai_next) {
        const SocketHandle socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (socket == kInvalidSocket) {
            continue;
        }
        if (connectWithTimeout(socket, address, kConnectTimeoutSeconds)) {
            result = socket;
        } else {
            closeSocket(socket);
        }
    }
    freeaddrinfo(addresses);
    if (result != kInvalidSocket) {
        setTimeouts(result, kReceiveTimeoutSeconds);
        // The window acknowledgements are small sends. Without TCP_NODELAY, Nagle's algorithm holds each one until the server's
        // delayed ACK arrives, which slows every window.
        int noDelay = 1;
        setsockopt(result, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
    }
    return result;
}

void sendAll(SocketHandle socket, const std::vector<std::uint8_t>& bytes) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const int sent = ::send(socket, reinterpret_cast<const char*>(bytes.data() + offset), static_cast<int>(bytes.size() - offset),
                                flags);
        if (sent <= 0) {
            throw std::runtime_error("File server connection failed while sending");
        }
        offset += static_cast<std::size_t>(sent);
    }
}

std::vector<std::uint8_t> receiveExact(SocketHandle socket, std::size_t count) {
    std::vector<std::uint8_t> result(count);
    std::size_t offset = 0;
    while (offset < count) {
        const int received = ::recv(socket, reinterpret_cast<char*>(result.data() + offset), static_cast<int>(count - offset), 0);
        if (received == 0) {
            throw std::runtime_error("File server closed the connection");
        }
        if (received < 0) {
            throw std::runtime_error("File server connection failed or timed out");
        }
        offset += static_cast<std::size_t>(received);
    }
    return result;
}

void appendU16LE(std::vector<std::uint8_t>& data, std::uint16_t value) {
    data.push_back(static_cast<std::uint8_t>(value & 0xFF));
    data.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void appendU32LE(std::vector<std::uint8_t>& data, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        data.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
    }
}

std::uint16_t readU16LE(const std::vector<std::uint8_t>& data, std::size_t offset) {
    return static_cast<std::uint16_t>(data[offset] | (data[offset + 1] << 8));
}

std::uint32_t readU32LE(const std::vector<std::uint8_t>& data, std::size_t offset) {
    return static_cast<std::uint32_t>(data[offset]) | (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16) | (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

// Sends the handshake and returns the ids of the latest Gw.exe and the manifest. The 32-byte reply starts with a 4-byte packet header:
// the manifest's id is at offset 8 and the Gw.exe's at offset 28.
GwRevision handshake(SocketHandle socket) {
    std::vector<std::uint8_t> request;
    request.push_back(1);
    appendU32LE(request, 0);
    appendU16LE(request, 0xF1);
    appendU16LE(request, 0x10);
    appendU32LE(request, 1);
    appendU32LE(request, 0);
    appendU32LE(request, 0);
    sendAll(socket, request);
    const std::vector<std::uint8_t> reply = receiveExact(socket, 32);
    GwRevision revision;
    revision.manifest = static_cast<std::int32_t>(readU32LE(reply, 8));
    revision.exe = static_cast<std::int32_t>(readU32LE(reply, 28));
    return revision;
}

// Asks for the file's details. The server answers with a metadata message first, then the details.
GwFileInfo requestFile(SocketHandle socket, std::int32_t fileId) {
    std::vector<std::uint8_t> request;
    appendU16LE(request, 0x3F2);
    appendU16LE(request, 0xC);
    appendU32LE(request, static_cast<std::uint32_t>(fileId));
    appendU32LE(request, 0);
    sendAll(socket, request);

    const std::vector<std::uint8_t> metadata = receiveExact(socket, 4);
    const std::uint16_t header = readU16LE(metadata, 0);
    if (header == 0x4F2) {
        throw std::runtime_error("Error 0x4F2: could not find file " + std::to_string(fileId));
    }
    if (header != 0x5F2) {
        char text[96];
        std::snprintf(text, sizeof(text), "Error: unexpected file response for %d; expected 0x5F2, got 0x%X", fileId, header);
        throw std::runtime_error(text);
    }

    const std::vector<std::uint8_t> details = receiveExact(socket, 16);
    GwFileInfo info;
    info.fileId = static_cast<std::int32_t>(readU32LE(details, 0));
    info.sizeDecompressed = static_cast<std::int32_t>(readU32LE(details, 4));
    info.sizeCompressed = static_cast<std::int32_t>(readU32LE(details, 8));
    info.crc = static_cast<std::int32_t>(readU32LE(details, 12));
    if (info.fileId != fileId) {
        throw std::runtime_error("File server answered for file " + std::to_string(info.fileId) + " instead of " + std::to_string(fileId));
    }
    return info;
}

// Asks for the next window of bytes. A window never asks for more than the file still has to send: asking for more (for a file under
// 64 KB, the first window) makes the server reset the connection.
void requestWindow(SocketHandle socket, std::size_t outstanding) {
    const std::uint32_t bytes = static_cast<std::uint32_t>(std::min<std::size_t>(kWindowBytes, outstanding));
    std::vector<std::uint8_t> request;
    appendU16LE(request, 0x7F3);
    appendU16LE(request, 0x8);
    appendU32LE(request, bytes);
    sendAll(socket, request);
}

// CRC-32 with the reflected polynomial 0xEDB88320, continued from previous as zlib's crc32 is.
std::uint32_t crc32Update(std::uint32_t previous, const std::uint8_t* data, std::size_t size) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> built{};
        for (std::uint32_t index = 0; index < 256; ++index) {
            std::uint32_t value = index;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1) ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
            }
            built[index] = value;
        }
        return built;
    }();
    std::uint32_t value = ~previous;
    for (std::size_t index = 0; index < size; ++index) {
        value = table[(value ^ data[index]) & 0xFF] ^ (value >> 8);
    }
    return ~value;
}

// The addresses behind each file-server name, from a DNS lookup of all twelve. The names share addresses and the answers rotate, so the
// lookup is repeated every ten minutes.
constexpr auto kAddressRefresh = std::chrono::minutes(10);

using NameAddresses = std::array<std::vector<std::string>, kFileServerCount>;

NameAddresses resolveNames() {
    NameAddresses names;
    ensureNetworkStarted();
    for (int index = 0; index < kFileServerCount; ++index) {
        const std::string host = "file" + std::to_string(index + 1) + ".arenanetworks.com";
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* found = nullptr;
        if (getaddrinfo(host.c_str(), "6112", &hints, &found) != 0) {
            continue;
        }
        for (addrinfo* entry = found; entry != nullptr; entry = entry->ai_next) {
            char text[NI_MAXHOST];
            if (getnameinfo(entry->ai_addr, static_cast<socklen_t>(entry->ai_addrlen), text, sizeof(text), nullptr, 0, NI_NUMERICHOST) != 0) {
                continue;
            }
            const std::string address = text;
            if (std::find(names[index].begin(), names[index].end(), address) == names[index].end()) {
                names[index].push_back(address);
            }
        }
        freeaddrinfo(found);
    }
    return names;
}

// The most connections open at once, across all addresses: there are twelve file servers.
constexpr int kMaxOpenConnections = 12;

// One lock per address. The servers stop answering handshakes when a client has more than about one connection open to an address, so
// each address serves one connection at a time.
class AddressLocks {
public:
    // Holds one address, which is free again when the hold goes out of scope.
    class Hold {
    public:
        Hold() = default;
        Hold(Hold&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)), address_(std::move(other.address_)) {}
        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;
        Hold& operator=(Hold&&) = delete;
        ~Hold() {
            if (owner_) {
                owner_->release(address_);
            }
        }

        const std::string& address() const { return address_; }

    private:
        friend class AddressLocks;
        Hold(AddressLocks* owner, std::string address) : owner_(owner), address_(std::move(address)) {}
        AddressLocks* owner_ = nullptr;
        std::string address_;
    };

    // The addresses that may be tried, in order: those of the names from first on, then the rest, leaving out any in skip. When only
    // isn't -1, only that name's addresses are listed.
    std::vector<std::string> candidates(int first, const std::set<std::string>& skip, int only) {
        refreshIfStale();
        std::vector<std::string> result;
        std::lock_guard<std::mutex> lock(mutex_);
        for (int step = 0; step < kFileServerCount; ++step) {
            const int index = (first + step) % kFileServerCount;
            if (only >= 0 && index != only) {
                continue;
            }
            for (const std::string& address : names_[index]) {
                if (skip.count(address) == 0 && std::find(result.begin(), result.end(), address) == result.end()) {
                    result.push_back(address);
                }
            }
        }
        return result;
    }

    // Waits until one of the candidates is free, and takes the first free one. candidates must not be empty.
    Hold acquire(const std::vector<std::string>& candidates) {
        std::unique_lock<std::mutex> lock(mutex_);
        std::string taken;
        ready_.wait(lock, [&] {
            if (open_ >= kMaxOpenConnections) {
                return false;
            }
            for (const std::string& address : candidates) {
                if (!busy_[address]) {
                    taken = address;
                    return true;
                }
            }
            return false;
        });
        busy_[taken] = true;
        ++open_;
        return Hold(this, taken);
    }

private:
    void refreshIfStale() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (resolved_ && std::chrono::steady_clock::now() - resolvedAt_ < kAddressRefresh) {
                return;
            }
        }
        NameAddresses fresh = resolveNames();
        const bool any = std::any_of(fresh.begin(), fresh.end(), [](const auto& list) { return !list.empty(); });
        if (!any) {
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        names_ = std::move(fresh);
        resolved_ = true;
        resolvedAt_ = std::chrono::steady_clock::now();
    }

    void release(const std::string& address) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            busy_[address] = false;
            --open_;
        }
        ready_.notify_all();
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    NameAddresses names_;
    bool resolved_ = false;
    std::chrono::steady_clock::time_point resolvedAt_;
    std::map<std::string, bool> busy_;
    int open_ = 0;
};

// Never destroyed, for the same reason as the download pool.
AddressLocks& addressLocks() {
    static AddressLocks* const locks = new AddressLocks();
    return *locks;
}

// One connection to a file server, owned by the job that uses it. The server serves one file per connection and closes it after the
// download, so the connection is never reused. It holds its file server's name from the time it is opened until it closes.
class ServerConnection {
public:
    ServerConnection(SocketHandle handle, AddressLocks::Hold hold) : handle_(handle), hold_(std::move(hold)) {}
    ServerConnection(ServerConnection&& other) noexcept
        : handle_(std::exchange(other.handle_, kInvalidSocket)), hold_(std::move(other.hold_)) {}
    ServerConnection(const ServerConnection&) = delete;
    ServerConnection& operator=(const ServerConnection&) = delete;
    ServerConnection& operator=(ServerConnection&&) = delete;
    ~ServerConnection() {
        if (handle_ != kInvalidSocket) {
            closeSocket(handle_);
        }
    }

    SocketHandle handle() const { return handle_; }

private:
    SocketHandle handle_;
    AddressLocks::Hold hold_;
};

// Connects to the first file server address that answers the handshake, starting with the addresses of preferredServer's name. latest
// receives the latest Gw.exe's id.
ServerConnection connectToServer(int preferredServer, std::int32_t& latest) {
    ensureNetworkStarted();
    const int first = ((preferredServer - 1) % kFileServerCount + kFileServerCount) % kFileServerCount;
    std::set<std::string> tried;
    for (;;) {
        const std::vector<std::string> candidates = addressLocks().candidates(first, tried, -1);
        if (candidates.empty()) {
            break;
        }
        AddressLocks::Hold hold = addressLocks().acquire(candidates);
        tried.insert(hold.address());
        const SocketHandle handle = connectTo(hold.address());
        if (handle == kInvalidSocket) {
            continue;
        }
        ServerConnection connection(handle, std::move(hold));
        try {
            latest = handshake(handle).exe;
            return connection;
        } catch (const std::runtime_error&) {
            // This server didn't answer the handshake, so the next one is tried. The connection closes when it goes out of scope.
        }
    }
    throw std::runtime_error("Failed to connect to ArenaNet file servers");
}

// GwInflate: decodes the LZ77 and Huffman stream ArenaNet sends for a file. The same decoder handles every file, Gw.exe included.
    namespace
    {
        constexpr std::uint32_t kNone = 0xFFFFFFFFu;

        struct Table1Entry
        {
            std::uint32_t first_encoding;
            std::int64_t last_index;
        };

        constexpr std::array<Table1Entry, 14> kTable1{{
            {0xA0000000, 2}, {0x60000000, 6}, {0x40000000, 10}, {0x20000000, 18},
            {0x12000000, 25}, {0x0C000000, 31}, {0x07000000, 41}, {0x03000000, 57},
            {0x01600000, 70}, {0x00F00000, 77}, {0x00C00000, 83}, {0x00B00000, 87},
            {0x00A00000, 95}, {0x00000000, 255},
        }};

        constexpr std::array<std::uint8_t, 256> kTable2{{
            0x08, 0x09, 0x0A, 0x00, 0x07, 0x0B, 0x0C, 0x06, 0x29, 0x2A, 0xE0, 0x04, 0x05, 0x20, 0x28, 0x2B, 0x2C, 0x40,
            0x4A, 0x03, 0x0D, 0x25, 0x26, 0x27, 0x48, 0x49, 0x24, 0x47, 0x4B, 0x4C, 0x69, 0x6A, 0x23, 0x46, 0x60, 0x63,
            0x67, 0x68, 0x88, 0x89, 0xA0, 0xE8, 0x01, 0x02, 0x2D, 0x43, 0x44, 0x45, 0x65, 0x66, 0x80, 0x87, 0x8A, 0xA8,
            0xA9, 0xC0, 0xC9, 0xE9, 0x0E, 0x4D, 0x64, 0x6B, 0x6C, 0x84, 0x85, 0x8B, 0xA4, 0xA5, 0xAA, 0xC8, 0xE5, 0x83,
            0x86, 0xA6, 0xA7, 0xC7, 0xCA, 0xE7, 0x22, 0x2E, 0x8C, 0xC4, 0xE4, 0xE6, 0x4E, 0x6D, 0xC6, 0xEC, 0x0F, 0x10,
            0x11, 0x8D, 0xAB, 0xAC, 0xCC, 0xEA, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D,
            0x1E, 0x1F, 0x21, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D,
            0x3E, 0x3F, 0x41, 0x42, 0x4F, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C,
            0x5D, 0x5E, 0x5F, 0x61, 0x62, 0x6E, 0x6F, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A,
            0x7B, 0x7C, 0x7D, 0x7E, 0x7F, 0x81, 0x82, 0x8E, 0x8F, 0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98,
            0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F, 0xA1, 0xA2, 0xA3, 0xAD, 0xAE, 0xAF, 0xB0, 0xB1, 0xB2, 0xB3, 0xB4,
            0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF, 0xC1, 0xC2, 0xC3, 0xC5, 0xCB, 0xCD, 0xCE,
            0xCF, 0xD0, 0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF, 0xE1,
            0xE2, 0xE3, 0xEB, 0xED, 0xEE, 0xEF, 0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFB,
            0xFC, 0xFD, 0xFE, 0xFF,
        }};

        constexpr std::array<std::uint8_t, 32> kTable3{{
            0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0A, 0x0C, 0x0E, 0x10, 0x14, 0x18, 0x1C,
            0x20, 0x28, 0x30, 0x38, 0x40, 0x50, 0x60, 0x70, 0x80, 0xA0, 0xC0, 0xE0, 0xFF, 0x00, 0x00, 0x00,
        }};

        constexpr std::array<std::uint8_t, 29> kExtraBitsLength{{
            0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
            3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
        }};

        constexpr std::array<std::uint8_t, 32> kExtraBitsDistance{{
            0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
            7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14,
        }};

        constexpr std::array<std::uint16_t, 48> kBacktrackTable{{
            0x0000, 0x0001, 0x0002, 0x0003, 0x0004, 0x0006, 0x0008, 0x000C,
            0x0010, 0x0018, 0x0020, 0x0030, 0x0040, 0x0060, 0x0080, 0x00C0,
            0x0100, 0x0180, 0x0200, 0x0300, 0x0400, 0x0600, 0x0800, 0x0C00,
            0x1000, 0x1800, 0x2000, 0x3000, 0x4000, 0x6000, 0x0100, 0x0302,
            0x0504, 0x0706, 0x0A08, 0x0E0C, 0x1410, 0x1C18, 0x2820, 0x3830,
            0x5040, 0x7060, 0xA080, 0xE0C0, 0x00FF, 0x0000,
        }};

        std::uint32_t Shr32(std::uint64_t value, std::int64_t shift)
        {
            if (shift >= 32)
                return 0;
            if (shift < 0)
                throw std::runtime_error("invalid negative shift in compressed stream");
            return static_cast<std::uint32_t>(value >> shift);
        }

        std::uint32_t Shl32(std::uint64_t value, unsigned shift)
        {
            if (shift >= 32)
                return 0;
            return static_cast<std::uint32_t>(value << shift);
        }

        std::size_t WrapIndex(std::int64_t index, std::size_t size)
        {
            if (index < 0)
                index += static_cast<std::int64_t>(size);
            if (index < 0 || index >= static_cast<std::int64_t>(size))
                throw std::runtime_error("invalid index in compressed stream");
            return static_cast<std::size_t>(index);
        }

        class BitStream
        {
        public:
            explicit BitStream(const std::vector<std::uint8_t>& data) : input_(data)
            {
                if (data.size() < 8 || data.size() % 4)
                    throw std::runtime_error("compressed stream is truncated or unaligned");
                buf1_ = ReadLe32(0);
                buf2_ = ReadLe32(4);
            }

            std::uint32_t Peek(unsigned count) const
            {
                return Shr32(buf1_, 32 - static_cast<std::int64_t>(count));
            }

            std::uint32_t Read(unsigned count)
            {
                const std::uint32_t result = Peek(count);
                Consume(count);
                return result;
            }

            void Consume(unsigned count)
            {
                buf1_ = Shr32(buf2_, 32 - static_cast<std::int64_t>(count)) | Shl32(buf1_, count);
                if (avail_ < static_cast<std::int64_t>(count))
                {
                    if (index_ == input_.size())
                    {
                        avail_ = 0;
                        buf2_ = 0;
                    }
                    else
                    {
                        buf2_ = ReadLe32(index_);
                        index_ += 4;
                        const std::int64_t new_avail = avail_ + 32 - static_cast<std::int64_t>(count);
                        buf1_ |= Shr32(buf2_, new_avail);
                        buf2_ = Shl32(buf2_, static_cast<unsigned>(static_cast<std::int64_t>(count) - avail_));
                        avail_ = new_avail;
                    }
                }
                else
                {
                    avail_ -= count;
                    buf2_ = Shl32(buf2_, count);
                }
            }

        private:
            std::uint32_t ReadLe32(std::size_t offset) const
            {
                return static_cast<std::uint32_t>(input_[offset]) | (static_cast<std::uint32_t>(input_[offset + 1]) << 8)
                    | (static_cast<std::uint32_t>(input_[offset + 2]) << 16)
                    | (static_cast<std::uint32_t>(input_[offset + 3]) << 24);
            }

            const std::vector<std::uint8_t>& input_;
            std::uint32_t buf1_ = 0;
            std::uint32_t buf2_ = 0;
            std::size_t index_ = 8;
            std::int64_t avail_ = 32;
        };

        struct Node
        {
            std::uint32_t enc_len = 0;
            std::uint32_t value = 0;
        };

        struct Translation
        {
            std::int64_t first_encoding = 0;
            std::int64_t last_index = 0;
            std::uint32_t enc_len = 0;
        };

        class HuffmanTable
        {
        public:
            std::uint32_t NextCode(BitStream& stream) const
            {
                const Node node = nodes[stream.Peek(8)];
                std::uint32_t enc_len = node.enc_len;
                std::uint32_t enc_val = node.value;
                if (enc_len == kNone)
                {
                    const auto value = static_cast<std::int64_t>(stream.Peek(32));
                    const Translation* match = nullptr;
                    for (const auto& translation : translations_)
                    {
                        if (translation.first_encoding <= value)
                        {
                            match = &translation;
                            break;
                        }
                    }
                    if (!match)
                        throw std::runtime_error("invalid large Huffman symbol");
                    enc_len = match->enc_len;
                    const std::int64_t group_idx = (value - match->first_encoding) >> (32 - static_cast<std::int64_t>(enc_len));
                    enc_val = large_values_[WrapIndex(match->last_index - group_idx, large_values_.size())];
                }
                stream.Consume(enc_len);
                return enc_val;
            }

            std::array<Node, 256> nodes{};
            std::vector<Translation> translations_;
            std::vector<std::uint32_t> large_values_;
        };

        HuffmanTable BuildHuffmanTable(BitStream& stream)
        {
            std::array<std::int64_t, 32> roots{};
            roots.fill(kNone);
            const auto symbol_count = static_cast<std::int64_t>(stream.Read(16));
            std::vector<std::int64_t> follows(static_cast<std::size_t>(symbol_count), 0);
            std::int64_t total = 0;
            std::int64_t number = 0;
            std::int64_t symbol_idx = symbol_count - 1;

            while (symbol_idx != -1)
            {
                if (symbol_idx < 0)
                    throw std::runtime_error("invalid Huffman table");
                const std::uint32_t value = stream.Peek(32);
                std::size_t idx = 0;
                for (; idx < kTable1.size(); ++idx)
                {
                    if (kTable1[idx].first_encoding <= value)
                        break;
                }
                if (idx == kTable1.size())
                    throw std::runtime_error("invalid Huffman table");
                const auto bit_count = static_cast<std::int64_t>(idx) + 3;
                const auto offset = Shr32(value - kTable1[idx].first_encoding, 32 - bit_count);
                stream.Consume(static_cast<unsigned>(bit_count));
                const auto packed = kTable2[WrapIndex(kTable1[idx].last_index - offset, kTable2.size())];
                number = packed >> 5;
                const auto symbol_len = packed & 0x1F;
                if (symbol_len != 0 || symbol_count < 2)
                {
                    number += 1;
                    total += number;
                    for (std::int64_t step = 0; step < number; ++step)
                    {
                        if (symbol_idx < 0)
                            throw std::runtime_error("invalid Huffman table");
                        follows[static_cast<std::size_t>(symbol_idx)] = roots[symbol_len];
                        roots[symbol_len] = symbol_idx;
                        symbol_idx -= 1;
                    }
                }
                else
                {
                    symbol_idx -= number + 1;
                }
            }

            // A table whose lengths are all zero still has one symbol: the last one, whose code takes no bits.
            if (number != 0 && total == 0)
            {
                follows[WrapIndex(symbol_count - 1, follows.size())] = roots[0];
                roots[0] = symbol_count - 1;
                total = 1;
            }

            HuffmanTable huffman;
            std::int64_t next_encoding = 0;
            std::int64_t encoded = 0;
            for (std::uint32_t enc_len = 0; enc_len <= 8; ++enc_len)
            {
                std::int64_t current = roots[enc_len];
                while (current != static_cast<std::int64_t>(kNone))
                {
                    const std::int64_t first_symbol = next_encoding * (std::int64_t{1} << (8 - enc_len));
                    const std::int64_t span = std::int64_t{1} << (8 - enc_len);
                    for (std::int64_t index = first_symbol; index < first_symbol + span; ++index)
                        huffman.nodes[WrapIndex(index, huffman.nodes.size())] = {enc_len, static_cast<std::uint32_t>(current)};
                    current = follows[WrapIndex(current, follows.size())];
                    ++encoded;
                    --next_encoding;
                }
                next_encoding = (next_encoding << 1) + 1;
            }

            if (encoded == total)
                return huffman;

            huffman.translations_.assign(24, Translation{});
            for (std::uint32_t enc_len = 9; enc_len < 32; ++enc_len)
            {
                std::int64_t current = roots[enc_len];
                while (current != static_cast<std::int64_t>(kNone))
                {
                    const std::int64_t partial = next_encoding >> (enc_len - 8);
                    huffman.nodes[WrapIndex(partial, huffman.nodes.size())] = {kNone, 0};
                    huffman.large_values_.push_back(static_cast<std::uint32_t>(current));
                    current = follows[WrapIndex(current, follows.size())];
                    --next_encoding;
                }
                const std::int64_t first_encoding = (next_encoding + 1) * (std::int64_t{1} << (32 - enc_len));
                huffman.translations_[enc_len - 9] = Translation{
                    first_encoding,
                    static_cast<std::int64_t>(huffman.large_values_.size()) - 1,
                    enc_len,
                };
                next_encoding = (next_encoding << 1) + 1;
            }
            return huffman;
        }
    }

    std::vector<std::uint8_t> inflateGw(const std::vector<std::uint8_t>& data, std::size_t decompressed_size)
    {
        BitStream stream(data);
        stream.Consume(4);
        const std::uint32_t first_four_bits = stream.Read(4);

        std::vector<std::uint8_t> output;
        output.reserve(decompressed_size < (1u << 26) ? decompressed_size : (1u << 26));
        while (output.size() < decompressed_size)
        {
            const HuffmanTable literal_huffman = BuildHuffmanTable(stream);
            const HuffmanTable distance_huffman = BuildHuffmanTable(stream);
            const std::size_t block_size = (static_cast<std::size_t>(stream.Read(4)) + 1) * 4096;
            for (std::size_t step = 0; step < block_size; ++step)
            {
                if (output.size() >= decompressed_size)
                    break;
                std::uint32_t code = literal_huffman.NextCode(stream);
                if (code < 0x100)
                {
                    output.push_back(static_cast<std::uint8_t>(code));
                    continue;
                }
                if (code - 256 >= kExtraBitsLength.size())
                    throw std::runtime_error("invalid compressed length code");
                const std::uint32_t extra_bits = kExtraBitsLength[code - 256];
                code = kTable3[code - 256];
                if (extra_bits)
                    code |= stream.Read(extra_bits);
                const std::size_t backtrack_count = static_cast<std::size_t>(first_four_bits) + code + 1;

                code = distance_huffman.NextCode(stream);
                if (code >= kExtraBitsDistance.size())
                    throw std::runtime_error("invalid compressed distance code");
                const std::uint32_t distance_bits = kExtraBitsDistance[code];
                std::uint32_t backtrack = kBacktrackTable[code];
                if (distance_bits)
                    backtrack |= stream.Read(distance_bits);
                if (backtrack >= output.size())
                    throw std::runtime_error("invalid compressed back-reference");

                const std::size_t source = output.size() - backtrack - 1;
                for (std::size_t index = source; index < source + backtrack_count; ++index)
                {
                    if (output.size() >= decompressed_size)
                        break;
                    const std::uint8_t value = output[index];
                    output.push_back(value);
                }
            }
        }
        return output;
    }

// Downloads the file's compressed bytes on an open connection, in windows. The cancel flag is checked between chunks.
std::vector<std::uint8_t> downloadOn(SocketHandle socket, const GwFileInfo& info, const std::atomic<bool>& cancel,
                                     GwProgressCallback progress, void* context) {
    const std::size_t total = info.sizeCompressed > 0 ? static_cast<std::size_t>(info.sizeCompressed) : 0;
    std::vector<std::uint8_t> compressed;
    compressed.reserve(total);
    if (total > 0) {
        requestWindow(socket, total);
    }
    // Bytes received since the last window was requested. Once a full window has arrived, the next one is asked for.
    std::size_t sinceRequest = 0;
    while (compressed.size() < total) {
        if (cancel.load()) {
            throw std::runtime_error(kGwNetCancelledMessage);
        }

        const std::vector<std::uint8_t> metadata = receiveExact(socket, 4);
        const std::uint16_t header = readU16LE(metadata, 0);
        if (header != 0x6F2 && header != 0x6F3) {
            char text[64];
            std::snprintf(text, sizeof(text), "Unknown header in response %X", header);
            throw std::runtime_error(text);
        }
        // The chunk length includes the 4-byte header that was just read.
        const std::int64_t length = static_cast<std::int16_t>(readU16LE(metadata, 2)) - 4;
        if (length <= 0) {
            throw std::runtime_error("File server sent an empty chunk");
        }
        const std::size_t chunkSize = static_cast<std::size_t>(length);
        if (compressed.size() + chunkSize > total) {
            throw std::runtime_error("File server sent more data than the announced size");
        }

        const std::vector<std::uint8_t> chunk = receiveExact(socket, chunkSize);
        compressed.insert(compressed.end(), chunk.begin(), chunk.end());
        if (progress) {
            progress(context, compressed.size(), total);
        }

        sinceRequest += chunkSize;
        if (sinceRequest >= kWindowBytes && compressed.size() < total) {
            requestWindow(socket, total - compressed.size());
            sinceRequest -= kWindowBytes;
        }
    }
    return compressed;
}

std::optional<GwFileInfo> cachedLatest;
std::chrono::steady_clock::time_point cachedLatestAt;
std::mutex cachedLatestMutex;

struct DownloadJob {
    bool latest = false;
    std::int32_t fileId = 0;
    std::filesystem::path path;
    GwMode mode = GwMode::Ensure;
    GwProgressCallback progress = nullptr;
    GwDoneCallback done = nullptr;
    void* context = nullptr;
    std::shared_ptr<std::atomic<bool>> cancel;
};

// Writes the file through a temporary beside it, so a failed or cancelled write never leaves a partial file at path.
void writeFileAtomically(const std::filesystem::path& path, const std::vector<std::uint8_t>& data) {
    std::error_code error;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), error);
    }
    std::filesystem::path temporary = path;
    temporary += ".part";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw std::runtime_error("Could not write " + path.string());
        }
        output.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        output.close();
        if (output.fail()) {
            std::filesystem::remove(temporary, error);
            throw std::runtime_error("Could not write " + path.string());
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        throw std::runtime_error("Could not replace " + path.string() + ": " + error.message());
    }
}

// Runs one job on its own connection. The connection asks for the file's details, and the file at path is compared with them. Only in
// Ensure mode, when that comparison fails, does the job download, verify and write the file. It throws when any step fails.
void runJob(const DownloadJob& job, int preferredServer, GwFileInfo& info, GwOutcome& outcome) {
    std::atomic<bool> never{false};
    const std::atomic<bool>& cancel = job.cancel ? *job.cancel : never;
    std::int32_t latest = 0;
    ServerConnection connection = connectToServer(preferredServer, latest);
    info = requestFile(connection.handle(), job.latest ? latest : job.fileId);
    if (info.sizeDecompressed <= 0 || info.sizeCompressed <= 0) {
        throw std::runtime_error("File server sent an empty file " + std::to_string(info.fileId));
    }
    if (gwFileMatches(job.path, info)) {
        outcome = GwOutcome::Current;
        return;
    }
    if (job.mode == GwMode::CheckOnly) {
        outcome = GwOutcome::Outdated;
        return;
    }
    const std::vector<std::uint8_t> compressed = downloadOn(connection.handle(), info, cancel, job.progress, job.context);
    // The server stores a file without compression when both sizes are equal. The CRC check below still applies.
    const std::vector<std::uint8_t> data = info.sizeCompressed == info.sizeDecompressed
                                               ? compressed
                                               : inflateGw(compressed, static_cast<std::size_t>(info.sizeDecompressed));
    if (gwFileCrc(data, info.fileId) != static_cast<std::uint32_t>(info.crc)) {
        throw std::runtime_error("CRC mismatch for file " + std::to_string(info.fileId));
    }
    writeFileAtomically(job.path, data);
    outcome = GwOutcome::Downloaded;
}

// The queue of jobs and the workers that serve it. The pool is created once and never destroyed: its workers are detached, so they
// can't race the static destruction at exit.
class DownloadPool {
public:
    DownloadPool() {
        for (int index = 0; index < kDownloadThreads; ++index) {
            std::thread([this, index] { work(index); }).detach();
        }
    }

    void submit(std::shared_ptr<DownloadJob> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            queue_.push_back(std::move(job));
        }
        ready_.notify_one();
    }

private:
    void work(int index) {
        for (;;) {
            std::shared_ptr<DownloadJob> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [this] { return !queue_.empty(); });
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            GwFileInfo info;
            info.fileId = job->latest ? 0 : job->fileId;
            GwOutcome outcome = GwOutcome::Current;
            std::string error;
            try {
                // Workers start on different file servers, so the pool's connections don't all land on one.
                runJob(*job, index % kFileServerCount + 1, info, outcome);
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            // Outside the try, so a throwing callback can't report a second result.
            job->done(job->context, info, outcome, error);
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::shared_ptr<DownloadJob>> queue_;
};

DownloadPool& downloadPool() {
    static DownloadPool* const pool = new DownloadPool();
    return *pool;
}

void enqueue(std::shared_ptr<DownloadJob> job) {
    downloadPool().submit(std::move(job));
}

}  // namespace

GwRevision gwRevisionFromServer(int server) {
    if (server < 1 || server > kFileServerCount) {
        throw std::invalid_argument("File server number must be 1 to " + std::to_string(kFileServerCount));
    }
    ensureNetworkStarted();
    const std::vector<std::string> candidates = addressLocks().candidates(server - 1, {}, server - 1);
    if (candidates.empty()) {
        throw std::runtime_error("No address for file server " + std::to_string(server));
    }
    AddressLocks::Hold hold = addressLocks().acquire(candidates);
    const SocketHandle handle = connectTo(hold.address());
    if (handle == kInvalidSocket) {
        throw std::runtime_error("Could not connect to " + hold.address());
    }
    ServerConnection connection(handle, std::move(hold));
    return handshake(handle);
}

GwFileInfo gwFileDetails(std::int32_t fileId) {
    std::int32_t latest = 0;
    ServerConnection connection = connectToServer(1, latest);
    return requestFile(connection.handle(), fileId);
}

GwFileInfo latestGwInfo() {
    std::int32_t latest = 0;
    ServerConnection connection = connectToServer(1, latest);
    return requestFile(connection.handle(), latest);
}

GwFileInfo cachedLatestGwInfo() {
    // The lock is held while the request runs, so concurrent misses make one request.
    std::lock_guard<std::mutex> lock(cachedLatestMutex);
    const auto now = std::chrono::steady_clock::now();
    if (cachedLatest && now - cachedLatestAt < kLatestInfoLifetime) {
        return *cachedLatest;
    }
    cachedLatest = latestGwInfo();
    cachedLatestAt = now;
    return *cachedLatest;
}

void clearCachedLatestGwInfo() {
    std::lock_guard<std::mutex> lock(cachedLatestMutex);
    cachedLatest.reset();
}

void downloadFile(std::int32_t fileId, const std::filesystem::path& path, GwMode mode, GwProgressCallback progress, GwDoneCallback done,
                  void* context, std::shared_ptr<std::atomic<bool>> cancel) {
    if (!done) {
        throw std::invalid_argument("downloadFile needs a done callback");
    }
    auto job = std::make_shared<DownloadJob>();
    job->fileId = fileId;
    job->path = path;
    job->mode = mode;
    job->progress = progress;
    job->done = done;
    job->context = context;
    job->cancel = std::move(cancel);
    enqueue(std::move(job));
}

void downloadLatest(const std::filesystem::path& path, GwMode mode, GwProgressCallback progress, GwDoneCallback done, void* context,
                    std::shared_ptr<std::atomic<bool>> cancel) {
    if (!done) {
        throw std::invalid_argument("downloadLatest needs a done callback");
    }
    auto job = std::make_shared<DownloadJob>();
    job->latest = true;
    job->path = path;
    job->mode = mode;
    job->progress = progress;
    job->done = done;
    job->context = context;
    job->cancel = std::move(cancel);
    enqueue(std::move(job));
}

std::uint32_t gwFileCrc(std::span<const std::uint8_t> decompressed, std::int32_t fileId) {
    const std::uint32_t dataCrc = crc32Update(0, decompressed.data(), decompressed.size());
    std::vector<std::uint8_t> id;
    appendU32LE(id, static_cast<std::uint32_t>(fileId));
    return crc32Update(dataCrc, id.data(), id.size());
}

namespace {

// The gwFileCrc of a file on disk, read in pieces so a large file isn't held in memory. Returns nothing when the file can't be read.
std::optional<std::uint32_t> fileCrc(const std::filesystem::path& path, std::int32_t fileId) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return std::nullopt;
    }
    std::array<char, 64 * 1024> buffer{};
    std::uint32_t dataCrc = 0;
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        dataCrc = crc32Update(dataCrc, reinterpret_cast<const std::uint8_t*>(buffer.data()), static_cast<std::size_t>(input.gcount()));
    }
    if (input.bad()) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> id;
    appendU32LE(id, static_cast<std::uint32_t>(fileId));
    return crc32Update(dataCrc, id.data(), id.size());
}

}  // namespace

bool gwFileMatches(const std::filesystem::path& path, const GwFileInfo& expected) {
    if (expected.sizeDecompressed <= 0) {
        return false;
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error || size != static_cast<std::uintmax_t>(expected.sizeDecompressed)) {
        return false;
    }
    const std::optional<std::uint32_t> crc = fileCrc(path, expected.fileId);
    return crc && *crc == static_cast<std::uint32_t>(expected.crc);
}

bool gwFileIsCurrent(const std::filesystem::path& path, std::int32_t fileId) {
    struct Answer {
        std::mutex mutex;
        std::condition_variable ready;
        bool finished = false;
        GwOutcome outcome = GwOutcome::Outdated;
        std::string error;
    };
    Answer answer;
    downloadFile(fileId, path, GwMode::CheckOnly, nullptr,
                 [](void* context, const GwFileInfo&, GwOutcome outcome, const std::string& error) {
                     auto& waiting = *static_cast<Answer*>(context);
                     std::lock_guard<std::mutex> lock(waiting.mutex);
                     waiting.outcome = outcome;
                     waiting.error = error;
                     waiting.finished = true;
                     waiting.ready.notify_one();
                 },
                 &answer, nullptr);
    std::unique_lock<std::mutex> lock(answer.mutex);
    answer.ready.wait(lock, [&] { return answer.finished; });
    if (!answer.error.empty()) {
        throw std::runtime_error(answer.error);
    }
    return answer.outcome == GwOutcome::Current;
}

}  // namespace gwnet
