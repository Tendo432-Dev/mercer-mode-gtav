/*
 * websocket.hpp
 * -----------------------------------------------------------------------------
 * Self-contained, header-only RFC 6455 WebSocket endpoint (client + server).
 *
 * Design goals (per AGENTS.md):
 *   - Native Winsock2 on Windows, BSD sockets elsewhere (Proton/Wine friendly).
 *   - Strictly non-blocking game-thread API: the caller only touches two
 *     mutex-guarded queues (sendText / tryReceive). All socket I/O and the
 *     handshake run on a dedicated worker thread created by AsyncWebSocket.
 *   - Automatic client reconnect with backoff; server accepts one peer at a
 *     time and re-arms after a disconnect.
 *   - No exceptions escape into the game thread.
 *
 * Supported: text/binary data frames, continuation (fragmentation), ping/pong,
 * and close. Per-message compression is intentionally not negotiated.
 * -----------------------------------------------------------------------------
 */
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include "log.hpp"

namespace bridge {
namespace ws {

// ===========================================================================
// Platform shims
// ===========================================================================
#ifdef _WIN32
using socket_t = SOCKET;
using socklen_type = int;
constexpr socket_t kInvalidSocket = INVALID_SOCKET;
constexpr int kSocketError = SOCKET_ERROR;
#else
using socket_t = int;
using socklen_type = socklen_t;
constexpr socket_t kInvalidSocket = -1;
constexpr int kSocketError = -1;
#endif

inline void ensureNetworking() {
#ifdef _WIN32
    static std::once_flag once;
    std::call_once(once, []() {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    });
#endif
}

inline int lastSocketError() {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

inline bool isWouldBlock(int err) {
#ifdef _WIN32
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
#else
    return err == EWOULDBLOCK || err == EAGAIN || err == EINPROGRESS;
#endif
}

inline bool isConnectInProgress(int err) {
#ifdef _WIN32
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAEALREADY;
#else
    return err == EINPROGRESS;
#endif
}

inline void closeRaw(socket_t s) {
    if (s == kInvalidSocket) return;
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
}

inline bool setNonBlocking(socket_t s) {
#ifdef _WIN32
    u_long nonBlocking = 1;
    return ioctlsocket(s, FIONBIO, &nonBlocking) == 0;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(s, F_SETFL, flags | O_NONBLOCK) != -1;
#endif
}

inline int selectNfds(socket_t s) {
#ifdef _WIN32
    (void)s;
    return 0;
#else
    return static_cast<int>(s) + 1;
#endif
}

inline bool waitReadable(socket_t s, int timeoutMs) {
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(s, &rf);
    timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    return select(selectNfds(s), &rf, nullptr, nullptr, &tv) > 0;
}

inline bool waitWritable(socket_t s, int timeoutMs) {
    fd_set wf;
    FD_ZERO(&wf);
    FD_SET(s, &wf);
    timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    return select(selectNfds(s), nullptr, &wf, nullptr, &tv) > 0;
}

// ===========================================================================
// SHA-1 (needed for the RFC 6455 handshake accept key)
// ===========================================================================
class Sha1 {
public:
    Sha1() { reset(); }

    void reset() {
        h_[0] = 0x67452301u;
        h_[1] = 0xEFCDAB89u;
        h_[2] = 0x98BADCFEu;
        h_[3] = 0x10325476u;
        h_[4] = 0xC3D2E1F0u;
        totalBits_ = 0;
        bufLen_ = 0;
    }

    void update(const void* data, size_t len) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        totalBits_ += static_cast<uint64_t>(len) * 8u;
        while (len > 0) {
            const size_t take = (std::min)(len, kBlock - bufLen_);
            std::memcpy(buf_ + bufLen_, p, take);
            bufLen_ += take;
            p += take;
            len -= take;
            if (bufLen_ == kBlock) {
                processBlock(buf_);
                bufLen_ = 0;
            }
        }
    }

    std::array<uint8_t, 20> digest() {
        const uint64_t bitLen = totalBits_;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (bufLen_ != 56) update(&zero, 1);
        uint8_t lenBytes[8];
        for (int i = 0; i < 8; ++i) {
            lenBytes[i] = static_cast<uint8_t>(bitLen >> (56 - 8 * i));
        }
        update(lenBytes, 8);

        std::array<uint8_t, 20> out{};
        for (int i = 0; i < 5; ++i) {
            out[i * 4 + 0] = static_cast<uint8_t>(h_[i] >> 24);
            out[i * 4 + 1] = static_cast<uint8_t>(h_[i] >> 16);
            out[i * 4 + 2] = static_cast<uint8_t>(h_[i] >> 8);
            out[i * 4 + 3] = static_cast<uint8_t>(h_[i]);
        }
        return out;
    }

private:
    static constexpr size_t kBlock = 64;
    static uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }

    void processBlock(const uint8_t* block) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   (static_cast<uint32_t>(block[i * 4 + 3]));
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const uint32_t tmp = rol(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol(b, 30);
            b = a;
            a = tmp;
        }
        h_[0] += a;
        h_[1] += b;
        h_[2] += c;
        h_[3] += d;
        h_[4] += e;
    }

    uint32_t h_[5]{};
    uint64_t totalBits_ = 0;
    uint8_t buf_[kBlock]{};
    size_t bufLen_ = 0;
};

inline std::string base64Encode(const uint8_t* data, size_t len) {
    static const char* table =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < len) {
        const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                           (static_cast<uint32_t>(data[i + 1]) << 8) |
                           (static_cast<uint32_t>(data[i + 2]));
        out += table[(v >> 18) & 0x3F];
        out += table[(v >> 12) & 0x3F];
        out += table[(v >> 6) & 0x3F];
        out += table[v & 0x3F];
        i += 3;
    }
    if (i < len) {
        const bool two = (i + 1 < len);
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (two) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        out += table[(v >> 18) & 0x3F];
        out += table[(v >> 12) & 0x3F];
        out += two ? table[(v >> 6) & 0x3F] : '=';
        out += '=';
    }
    return out;
}

inline std::string sha1Base64(const std::string& input) {
    Sha1 sha;
    sha.update(input.data(), input.size());
    const std::array<uint8_t, 20> d = sha.digest();
    return base64Encode(d.data(), d.size());
}

inline std::string randomKeyBase64() {
    static std::mutex rngMutex;
    static std::mt19937_64 rng(
        static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()) ^
        static_cast<uint64_t>(std::random_device{}()));
    std::array<uint8_t, 16> bytes{};
    {
        std::lock_guard<std::mutex> lock(rngMutex);
        for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
            const uint64_t v = rng();
            std::memcpy(bytes.data() + i, &v, 8);
        }
    }
    return base64Encode(bytes.data(), bytes.size());
}

// ===========================================================================
// AsyncWebSocket
// ===========================================================================
class AsyncWebSocket {
public:
    enum class Role { Client, Server };

    static constexpr size_t kMaxMessageBytes = 4u * 1024u * 1024u;  // 4 MiB
    static constexpr size_t kMaxQueuedMessages = 256;
    // A review, 11-29: bytes framed but not yet taken by the peer, at most; more = a peer that has stopped
    // reading, and the link is closed (a client then reconnects).
    static constexpr size_t kMaxWriteBufBytes = 16u * 1024u * 1024u;  // 16 MiB

    AsyncWebSocket(Role role, std::string host, uint16_t port, std::string path = "/")
        : role_(role), host_(std::move(host)), port_(port), path_(std::move(path)) {
        rng_.seed(static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()) ^
                  static_cast<uint64_t>(std::random_device{}()));
    }

    ~AsyncWebSocket() { stop(); }

    AsyncWebSocket(const AsyncWebSocket&) = delete;
    AsyncWebSocket& operator=(const AsyncWebSocket&) = delete;

    // Starts the worker thread. For servers, also creates the listening socket.
    bool start() {
        if (running_.load()) return true;
        ensureNetworking();
        if (role_ == Role::Server && listenSock_ == kInvalidSocket) {
            if (!setupListener()) {
                BR_LOG_ERROR("websocket: failed to bind %s:%u (err=%d)",
                             host_.c_str(), static_cast<unsigned>(port_), lastSocketError());
                return false;
            }
        }
        running_.store(true);
        worker_ = std::thread([this]() { run(); });
        return true;
    }

    void stop() {
        running_.store(false);
        if (worker_.joinable()) worker_.join();
        closeActiveSocket();
        if (listenSock_ != kInvalidSocket) {
            closeRaw(listenSock_);
            listenSock_ = kInvalidSocket;
        }
    }

    bool isOpen() const { return open_.load(); }

    // Non-blocking enqueue. Dropped silently when the peer is not connected.
    void sendText(const std::string& message) {
        if (!open_.load()) return;
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (outbound_.size() >= kMaxQueuedMessages) outbound_.pop_front();
        outbound_.push_back(message);
    }

    // Non-blocking dequeue. Returns false when the inbound queue is empty.
    bool tryReceive(std::string& out) {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (inbound_.empty()) return false;
        out = std::move(inbound_.front());
        inbound_.pop_front();
        return true;
    }

private:
    // ---------------------------------------------------------------------
    // Worker loop
    // ---------------------------------------------------------------------
    void run() {
        BR_LOG_INFO("websocket[%s] worker started", role_ == Role::Server ? "server" : "client");
        while (running_.load()) {
            if (sock_ == kInvalidSocket) {
                if (role_ == Role::Server) {
                    if (!acceptPending()) sleepInterruptible(20);
                    continue;
                }
                if (!connectClient()) {
                    sleepInterruptible(reconnectDelayMs_);
                    continue;
                }
            }
            if (!serviceConnected()) {
                onDisconnected();
                if (role_ == Role::Client) sleepInterruptible(reconnectDelayMs_);
            }
        }
        closeActiveSocket();
        BR_LOG_INFO("websocket worker stopped");
    }

    void onDisconnected() {
        open_.store(false);
        closeActiveSocket();
        std::lock_guard<std::mutex> lock(queueMutex_);
        outbound_.clear();
        inbound_.clear();
    }

    bool serviceConnected() {
        // A review, 11-29: a frozen peer (a debugger, a hung game) kept its TCP link open, and the link counted
        // as open for ever. The server sends every pump, so a client that has heard nothing for idleTimeoutMs_
        // closes it and the reconnect path runs. Not the server: GTA's frames stop on its loading screens, and
        // the guest has its own "host silent" handling.
        if (role_ == Role::Client && idleTimeoutMs_ > 0 &&
            std::chrono::steady_clock::now() - lastReceived_ > std::chrono::milliseconds(idleTimeoutMs_)) {
            BR_LOG_WARN("websocket client: nothing from the peer for %d ms - closing the link to reconnect", idleTimeoutMs_);
            return false;
        }
        fd_set rf;
        fd_set wf;
        FD_ZERO(&rf);
        FD_ZERO(&wf);
        FD_SET(sock_, &rf);

        bool wantWrite = false;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            wantWrite = !writeBuf_.empty() || !outbound_.empty();
        }
        if (wantWrite) FD_SET(sock_, &wf);

        timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 2000;  // 2 ms service tick

        const int ready = select(selectNfds(sock_), &rf, &wf, nullptr, &tv);
        if (ready < 0) {
            const int err = lastSocketError();
            if (isWouldBlock(err)) return true;
            return false;
        }
        if (ready == 0) return true;

        if (FD_ISSET(sock_, &rf)) {
            if (!pumpRead()) return false;
        }
        // A review, 11-29: only when the socket takes data - the queue was moved into writeBuf_ every 2 ms whether
        // or not the peer read it, so writeBuf_ grew without bound. What is half sent goes first, then the queue
        // (drainOutbound takes it only once writeBuf_ is empty; the queue keeps the newest kMaxQueuedMessages).
        if (FD_ISSET(sock_, &wf)) {
            if (!flushWrite()) return false;
            drainOutbound();
            if (!flushWrite()) return false;
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (writeBuf_.size() > kMaxWriteBufBytes) {
                BR_LOG_WARN("websocket: %zu bytes unsent - the peer is not reading; closing the link", writeBuf_.size());
                return false;
            }
        }
        return true;
    }

    void sleepInterruptible(int totalMs) {
        int slept = 0;
        while (slept < totalMs && running_.load()) {
            const int step = (std::min)(10, totalMs - slept);
            std::this_thread::sleep_for(std::chrono::milliseconds(step));
            slept += step;
        }
    }

    // ---------------------------------------------------------------------
    // Client connect + handshake
    // ---------------------------------------------------------------------
    bool connectClient() {
        ensureNetworking();
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        char portStr[8];
        std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(port_));

        addrinfo* result = nullptr;
        if (getaddrinfo(host_.c_str(), portStr, &hints, &result) != 0 || result == nullptr) {
            return false;
        }

        socket_t s = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
        if (s == kInvalidSocket) {
            freeaddrinfo(result);
            return false;
        }
        setNonBlocking(s);
        const int rc = connect(s, result->ai_addr, static_cast<int>(result->ai_addrlen));
        freeaddrinfo(result);

        if (rc == kSocketError) {
            const int err = lastSocketError();
            if (!isConnectInProgress(err)) {
                closeRaw(s);
                return false;
            }
            if (!waitWritable(s, connectTimeoutMs_)) {
                closeRaw(s);
                return false;
            }
            int soErr = 0;
            socklen_type len = sizeof(soErr);
            getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len);
            if (soErr != 0) {
                closeRaw(s);
                return false;
            }
        }

        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            writeBuf_.clear();
        }
        readBuf_.clear();
        sock_ = s;

        if (!handshakeClient()) {
            closeActiveSocket();
            return false;
        }
        lastReceived_ = std::chrono::steady_clock::now();
        open_.store(true);
        BR_LOG_INFO("websocket client connected to %s:%u", host_.c_str(), static_cast<unsigned>(port_));
        return true;
    }

    bool handshakeClient() {
        const std::string key = randomKeyBase64();
        std::string request;
        request += "GET " + path_ + " HTTP/1.1\r\n";
        request += "Host: " + host_ + ":" + std::to_string(port_) + "\r\n";
        request += "Upgrade: websocket\r\n";
        request += "Connection: Upgrade\r\n";
        request += "Sec-WebSocket-Key: " + key + "\r\n";
        request += "Sec-WebSocket-Version: 13\r\n\r\n";
        if (!sendAllRaw(request)) return false;

        std::string header;
        if (!readHttpHeaders(header, handshakeTimeoutMs_)) return false;
        return header.find(" 101 ") != std::string::npos || header.find("101 Switching") != std::string::npos;
    }

    // ---------------------------------------------------------------------
    // Server listener + handshake
    // ---------------------------------------------------------------------
    bool setupListener() {
        socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == kInvalidSocket) return false;

        int yes = 1;
#ifdef _WIN32
        // A review, 11-29: on Windows SO_REUSEADDR lets a second socket bind the same port and take its
        // connections; SO_EXCLUSIVEADDRUSE refuses it (the two cannot be combined). A rebind after a close can wait
        // for the old connection to end - the guest retries the listener with backoff.
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&yes),
                   static_cast<int>(sizeof(yes)));
#else
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes),
                   static_cast<int>(sizeof(yes)));
#endif

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port_);
        addr.sin_addr.s_addr = inet_addr(host_.c_str());
        if (addr.sin_addr.s_addr == INADDR_NONE) addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (bind(s, reinterpret_cast<sockaddr*>(&addr), static_cast<int>(sizeof(addr))) == kSocketError) {
            closeRaw(s);
            return false;
        }
        if (listen(s, 4) == kSocketError) {
            closeRaw(s);
            return false;
        }
        setNonBlocking(s);
        listenSock_ = s;
        BR_LOG_INFO("websocket server listening on ws://%s:%u", host_.c_str(), static_cast<unsigned>(port_));
        return true;
    }

    bool acceptPending() {
        if (listenSock_ == kInvalidSocket) return false;
        if (!waitReadable(listenSock_, 20)) return false;

        sockaddr_in peer{};
        socklen_type peerLen = sizeof(peer);
        socket_t client = accept(listenSock_, reinterpret_cast<sockaddr*>(&peer), &peerLen);
        if (client == kInvalidSocket) return false;
        setNonBlocking(client);

        readBuf_.clear();
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            writeBuf_.clear();
        }
        sock_ = client;

        if (!handshakeServer()) {
            BR_LOG_WARN("ws: handshake failed");
            closeActiveSocket();
            return false;
        }
        lastReceived_ = std::chrono::steady_clock::now();
        open_.store(true);
        BR_LOG_INFO("websocket server accepted peer %s", inet_ntoa(peer.sin_addr));
        return true;
    }

    bool handshakeServer() {
        std::string header;
        if (!readHttpHeaders(header, handshakeTimeoutMs_)) return false;

        // Browsers always send Origin and ignore CORS for WebSockets, so any web page
        // could otherwise reach this loopback server. Our native client never sends it.
        std::string lowered(header);
        for (char& c : lowered) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
        if (lowered.find("\r\norigin:") != std::string::npos) {
            BR_LOG_WARN("ws: rejected handshake with an Origin header (browser)");
            sendAllRaw("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n");
            return false;
        }

        const std::string keyTag = "Sec-WebSocket-Key:";
        size_t pos = header.find(keyTag);
        if (pos == std::string::npos) return false;
        pos += keyTag.size();
        while (pos < header.size() && (header[pos] == ' ' || header[pos] == '\t')) ++pos;
        size_t end = header.find("\r\n", pos);
        if (end == std::string::npos) return false;
        std::string key = header.substr(pos, end - pos);

        const std::string magic = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        const std::string accept = sha1Base64(key + magic);

        std::string response;
        response += "HTTP/1.1 101 Switching Protocols\r\n";
        response += "Upgrade: websocket\r\n";
        response += "Connection: Upgrade\r\n";
        response += "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
        return sendAllRaw(response);
    }

    // Reads bytes until the end of the HTTP header block. Any bytes past the
    // terminator (a pipelined WebSocket frame) are preserved in readBuf_.
    bool readHttpHeaders(std::string& headerOut, int timeoutMs) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        headerOut.clear();
        char tmp[1024];
        for (;;) {
            const size_t term = headerOut.find("\r\n\r\n");
            if (term != std::string::npos) {
                const size_t headerEnd = term + 4;
                const std::string rest = headerOut.substr(headerEnd);
                headerOut.resize(headerEnd);
                if (!rest.empty()) {
                    readBuf_.insert(readBuf_.end(), rest.begin(), rest.end());
                }
                return true;
            }
            if (std::chrono::steady_clock::now() > deadline) return false;
            if (!waitReadable(sock_, 50)) continue;

            const int n = recv(sock_, tmp, static_cast<int>(sizeof(tmp)), 0);
            if (n > 0) {
                headerOut.append(tmp, static_cast<size_t>(n));
                if (headerOut.size() > 64 * 1024) return false;
            } else if (n == 0) {
                return false;
            } else {
                const int err = lastSocketError();
                if (!isWouldBlock(err)) return false;
            }
        }
    }

    bool sendAllRaw(const std::string& data) {
        size_t offset = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(handshakeTimeoutMs_);
        while (offset < data.size()) {
            const int n = send(sock_, data.data() + offset, static_cast<int>(data.size() - offset), 0);
            if (n > 0) {
                offset += static_cast<size_t>(n);
            } else if (n == kSocketError) {
                const int err = lastSocketError();
                if (isWouldBlock(err)) {
                    if (std::chrono::steady_clock::now() > deadline) return false;
                    waitWritable(sock_, 100);
                    continue;
                }
                return false;
            } else {
                return false;
            }
        }
        return true;
    }

    // ---------------------------------------------------------------------
    // Frame receive
    // ---------------------------------------------------------------------
    bool pumpRead() {
        uint8_t tmp[8192];
        for (;;) {
            const int n = recv(sock_, reinterpret_cast<char*>(tmp), static_cast<int>(sizeof(tmp)), 0);
            if (n > 0) {
                lastReceived_ = std::chrono::steady_clock::now();
                readBuf_.insert(readBuf_.end(), tmp, tmp + n);
                if (readBuf_.size() > kMaxMessageBytes * 2) return false;
            } else if (n == 0) {
                return false;
            } else {
                const int err = lastSocketError();
                if (isWouldBlock(err)) break;
                return false;
            }
        }
        return parseFrames();
    }

    bool parseFrames() {
        for (;;) {
            if (readBuf_.size() < 2) return true;

            const uint8_t b0 = readBuf_[0];
            const uint8_t b1 = readBuf_[1];
            const bool fin = (b0 & 0x80) != 0;
            const uint8_t opcode = b0 & 0x0F;
            const bool masked = (b1 & 0x80) != 0;
            uint64_t payloadLen = b1 & 0x7F;
            size_t pos = 2;

            if (payloadLen == 126) {
                if (readBuf_.size() < 4) return true;
                payloadLen = (static_cast<uint64_t>(readBuf_[2]) << 8) | readBuf_[3];
                pos = 4;
            } else if (payloadLen == 127) {
                if (readBuf_.size() < 10) return true;
                payloadLen = 0;
                for (int i = 0; i < 8; ++i) {
                    payloadLen = (payloadLen << 8) | readBuf_[2 + i];
                }
                pos = 10;
            }

            if (payloadLen > kMaxMessageBytes) return false;

            const size_t maskLen = masked ? 4 : 0;
            const size_t total = pos + maskLen + static_cast<size_t>(payloadLen);
            if (readBuf_.size() < total) return true;

            uint8_t maskKey[4]{};
            if (masked) std::memcpy(maskKey, readBuf_.data() + pos, 4);

            std::string payload;
            payload.resize(static_cast<size_t>(payloadLen));
            const uint8_t* src = readBuf_.data() + pos + maskLen;
            for (size_t i = 0; i < payload.size(); ++i) {
                payload[i] = static_cast<char>(masked ? (src[i] ^ maskKey[i & 3]) : src[i]);
            }

            readBuf_.erase(readBuf_.begin(), readBuf_.begin() + static_cast<std::ptrdiff_t>(total));

            if (!handleFrame(opcode, fin, payload)) return false;
        }
    }

    bool handleFrame(uint8_t opcode, bool fin, const std::string& payload) {
        switch (opcode) {
            case 0x0:  // continuation
                if (!fragmenting_) return false;
                fragmentData_ += payload;
                if (fragmentData_.size() > kMaxMessageBytes) return false;
                if (fin) {
                    enqueueInbound(fragmentData_);
                    fragmentData_.clear();
                    fragmenting_ = false;
                }
                return true;

            case 0x1:  // text
            case 0x2:  // binary
                if (!fin) {
                    fragmenting_ = true;
                    fragmentOpcode_ = opcode;
                    fragmentData_ = payload;
                } else {
                    enqueueInbound(payload);
                }
                return true;

            case 0x8:  // close
                BR_LOG_INFO("websocket peer sent close");
                return false;

            case 0x9:  // ping -> pong
                enqueueFrame(0xA, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
                return true;

            case 0xA:  // pong
                return true;

            default:
                BR_LOG_WARN("ws: unexpected opcode 0x%X", opcode);
                return false;
        }
    }

    void enqueueInbound(const std::string& message) {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (inbound_.size() >= kMaxQueuedMessages) inbound_.pop_front();
        inbound_.push_back(message);
    }

    // ---------------------------------------------------------------------
    // Frame send
    // ---------------------------------------------------------------------
    void drainOutbound() {
        std::deque<std::string> local;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (!writeBuf_.empty()) return;   // what is half sent goes first (serviceConnected)
            local.swap(outbound_);
        }
        for (const std::string& message : local) {
            enqueueFrame(0x1, reinterpret_cast<const uint8_t*>(message.data()), message.size());
        }
    }

    void enqueueFrame(uint8_t opcode, const uint8_t* data, size_t len) {
        uint8_t header[14];
        size_t headerLen = 0;
        header[0] = static_cast<uint8_t>(0x80 | (opcode & 0x0F));

        const bool mask = (role_ == Role::Client);
        uint8_t maskKey[4] = {0, 0, 0, 0};

        if (len < 126) {
            header[1] = static_cast<uint8_t>(len) | (mask ? 0x80 : 0x00);
            headerLen = 2;
        } else if (len <= 0xFFFF) {
            header[1] = static_cast<uint8_t>(126 | (mask ? 0x80 : 0x00));
            header[2] = static_cast<uint8_t>((len >> 8) & 0xFF);
            header[3] = static_cast<uint8_t>(len & 0xFF);
            headerLen = 4;
        } else {
            header[1] = static_cast<uint8_t>(127 | (mask ? 0x80 : 0x00));
            for (int i = 0; i < 8; ++i) {
                header[2 + i] = static_cast<uint8_t>((static_cast<uint64_t>(len) >> (56 - 8 * i)) & 0xFF);
            }
            headerLen = 10;
        }

        if (mask) {
            const uint32_t r = static_cast<uint32_t>(rng_());
            maskKey[0] = static_cast<uint8_t>(r & 0xFF);
            maskKey[1] = static_cast<uint8_t>((r >> 8) & 0xFF);
            maskKey[2] = static_cast<uint8_t>((r >> 16) & 0xFF);
            maskKey[3] = static_cast<uint8_t>((r >> 24) & 0xFF);
            std::memcpy(header + headerLen, maskKey, 4);
            headerLen += 4;
        }

        std::lock_guard<std::mutex> lock(queueMutex_);
        writeBuf_.insert(writeBuf_.end(), header, header + headerLen);
        const size_t dataStart = writeBuf_.size();
        writeBuf_.insert(writeBuf_.end(), data, data + len);
        if (mask) {
            for (size_t i = 0; i < len; ++i) {
                writeBuf_[dataStart + i] = static_cast<uint8_t>(writeBuf_[dataStart + i] ^ maskKey[i & 3]);
            }
        }
    }

    bool flushWrite() {
        std::lock_guard<std::mutex> lock(queueMutex_);
        while (!writeBuf_.empty()) {
            const int n = send(sock_, reinterpret_cast<const char*>(writeBuf_.data()),
                               static_cast<int>(writeBuf_.size()), 0);
            if (n > 0) {
                writeBuf_.erase(writeBuf_.begin(), writeBuf_.begin() + n);
            } else if (n == kSocketError) {
                const int err = lastSocketError();
                if (isWouldBlock(err)) return true;
                return false;
            } else {
                return false;
            }
        }
        return true;
    }

    void closeActiveSocket() {
        open_.store(false);
        if (sock_ != kInvalidSocket) {
            closeRaw(sock_);
            sock_ = kInvalidSocket;
        }
        readBuf_.clear();
        fragmentData_.clear();
        fragmenting_ = false;
        std::lock_guard<std::mutex> lock(queueMutex_);
        writeBuf_.clear();
    }

    // ---------------------------------------------------------------------
    // State
    // ---------------------------------------------------------------------
    Role role_;
    std::string host_;
    uint16_t port_;
    std::string path_;

    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<bool> open_{false};

    socket_t sock_ = kInvalidSocket;
    socket_t listenSock_ = kInvalidSocket;

    std::mutex queueMutex_;
    std::deque<std::string> outbound_;
    std::deque<std::string> inbound_;
    std::vector<uint8_t> writeBuf_;

    std::vector<uint8_t> readBuf_;
    std::string fragmentData_;
    uint8_t fragmentOpcode_ = 0;
    bool fragmenting_ = false;

    std::mt19937_64 rng_;

    int connectTimeoutMs_ = 1000;
    int handshakeTimeoutMs_ = 2000;
    int reconnectDelayMs_ = 1000;
    int idleTimeoutMs_ = 5000;   // a client: nothing received this long = the peer is frozen (serviceConnected)
    std::chrono::steady_clock::time_point lastReceived_ = std::chrono::steady_clock::now();
};

}  // namespace ws
}  // namespace bridge
