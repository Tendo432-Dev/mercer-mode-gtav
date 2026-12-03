// Harness for shared/websocket.hpp: browser handshakes (Origin) are refused,
// the native client still connects. No game needed; uses port 18080; exit code = failures.
// Build from the repo root in an x86 or x64 VS dev prompt:
//   cl /EHsc /std:c++17 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Ishared tests\ws_origin_test.cpp ws2_32.lib
#include "websocket.hpp"
#include <cstdio>

using bridge::ws::AsyncWebSocket;
static const uint16_t kPort = 18080;

// Sends a raw browser-style upgrade request and returns the server's first response bytes.
static std::string rawHandshake(bool withOrigin) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(kPort);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(s, (sockaddr*)&a, sizeof(a)) != 0) { closesocket(s); return "<connect failed>"; }
    std::string req = "GET / HTTP/1.1\r\nHost: 127.0.0.1:18080\r\nUpgrade: websocket\r\n"
                      "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                      "Sec-WebSocket-Version: 13\r\n";
    if (withOrigin) req += "Origin: https://evil.example\r\n";
    req += "\r\n";
    send(s, req.data(), (int)req.size(), 0);
    DWORD to = 3000; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof(to));
    char buf[512]; int n = recv(s, buf, sizeof(buf) - 1, 0);
    closesocket(s);
    return n > 0 ? std::string(buf, n) : std::string("<no response / closed>");
}

static bool waitOpen(AsyncWebSocket& w, int ms) {
    for (int i = 0; i < ms / 20; ++i) { if (w.isOpen()) return true; Sleep(20); }
    return false;
}

int main() {
    int fails = 0;
    AsyncWebSocket server(AsyncWebSocket::Role::Server, "127.0.0.1", kPort);
    if (!server.start()) { std::puts("FAIL server start"); return 1; }
    Sleep(200);

    std::string r1 = rawHandshake(true);
    bool t1 = r1.find("403") != std::string::npos && r1.find("101") == std::string::npos;
    std::printf("%s 1. browser handshake (Origin) refused -> %s\n", t1 ? "PASS" : "FAIL",
                r1.substr(0, r1.find("\r\n")).c_str());
    fails += !t1;

    AsyncWebSocket client(AsyncWebSocket::Role::Client, "127.0.0.1", kPort);
    client.start();
    bool open = waitOpen(client, 5000) && waitOpen(server, 2000);
    std::string got;
    if (open) {
        client.sendText("{\"type\":\"client_frame\"}");
        for (int i = 0; i < 100 && !server.tryReceive(got); ++i) Sleep(20);
        server.sendText("{\"type\":\"server_frame\"}");
        std::string back;
        for (int i = 0; i < 100 && !client.tryReceive(back); ++i) Sleep(20);
        open = (got == "{\"type\":\"client_frame\"}") && (back == "{\"type\":\"server_frame\"}");
    }
    std::printf("%s 2. native client connects + round-trips a frame\n", open ? "PASS" : "FAIL");
    fails += !open;

    // While the native peer holds the slot, a browser attempt must not replace it.
    rawHandshake(true);
    Sleep(300);
    bool still = client.isOpen() && server.isOpen();
    std::printf("%s 3. native peer still connected after a browser attempt\n", still ? "PASS" : "FAIL");
    fails += !still;

    client.stop();
    server.stop();
    std::printf("%d failure(s)\n", fails);
    return fails;
}
