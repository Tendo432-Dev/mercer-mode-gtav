#include "bridge_client.hpp"

#include "log.hpp"

namespace bridge {

BridgeClient::BridgeClient(std::string host, uint16_t port)
    : socket_(ws::AsyncWebSocket::Role::Client, std::move(host), port, "/bridge") {}

void BridgeClient::start() {
    socket_.start();
}

void BridgeClient::stop() {
    socket_.stop();
}

void BridgeClient::pushClientFrame(const ClientFrame& frame) {
    if (!socket_.isOpen()) return;
    socket_.sendText(encodeClientFrame(frame));
}

bool BridgeClient::pollServerFrame(ServerFrame& out) {
    std::string message;
    if (!socket_.tryReceive(message)) return false;

    ServerFrame frame;
    if (!decodeServerFrame(message, frame)) {
        BR_LOG_WARN("bridge: dropped malformed server frame (%u bytes)",
                    static_cast<unsigned>(message.size()));
        return false;
    }
    out = frame;
    return true;
}

}  // namespace bridge
