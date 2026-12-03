/*
 * bridge_client.hpp
 * -----------------------------------------------------------------------------
 * Game-thread-facing facade over the asynchronous WebSocket client.
 * All methods are non-blocking and safe to call every ScriptHook tick.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <string>

#include "protocol.hpp"
#include "websocket.hpp"

namespace bridge {

class BridgeClient {
public:
    BridgeClient(std::string host = "127.0.0.1", uint16_t port = 8080);

    void start();
    void stop();

    // Enqueue a ClientFrame for the background network thread to transmit.
    void pushClientFrame(const ClientFrame& frame);

    // Pop the next ServerFrame received from Prototype. Returns false if none.
    bool pollServerFrame(ServerFrame& out);

    bool connected() const { return socket_.isOpen(); }

private:
    ws::AsyncWebSocket socket_;
};

}  // namespace bridge
