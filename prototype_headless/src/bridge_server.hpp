/*
 * bridge_server.hpp
 * -----------------------------------------------------------------------------
 * Prototype-side WebSocket server orchestration.
 *
 * run() executes the frame pump on the thread created by DllMain:
 *   1. drain ClientFrames from the socket worker,
 *   2. feed them into the engine hooks,
 *   3. read back Mercer state + events,
 *   4. emit a ServerFrame.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "websocket.hpp"

namespace bridge {

class BridgeServer {
public:
    BridgeServer(std::string host = "127.0.0.1", uint16_t port = 8080);

    // Blocking; intended to run on its own thread. Returns when stopped.
    void run();

    // Safe to call from DllMain / another thread. Asynchronous.
    void requestStop();

    bool isRunning() const { return running_.load(); }

private:
    std::string host_;
    uint16_t port_;
    std::atomic<bool> running_{false};
    ws::AsyncWebSocket socket_;
};

}  // namespace bridge
