#include "bridge_server.hpp"

#include <chrono>
#include <thread>

#include "clock.hpp"
#include "hooks.hpp"
#include "log.hpp"
#include "prototype_hook.hpp"
#include "protocol.hpp"

namespace bridge {

namespace {

constexpr int kFramePumpMs = 16;  // ~60 Hz like the host game loop

}  // namespace

BridgeServer::BridgeServer(std::string host, uint16_t port)
    : host_(std::move(host)),
      port_(port),
      socket_(ws::AsyncWebSocket::Role::Server, host_, port_, "/bridge") {}

void BridgeServer::requestStop() {
    running_.store(false);
}

void BridgeServer::run() {
    BR_LOG_INFO("bridge_server: starting (ws://%s:%u)", host_.c_str(),
                static_cast<unsigned>(port_));

    hooks::initialize();

    if (!socket_.start()) {
        BR_LOG_ERROR("bridge_server: failed to start websocket server");
        return;
    }
    running_.store(true);

    uint64_t sequence = 0;

    while (running_.load()) {
        // 1. Ingest all pending host frames.
        std::string message;
        while (socket_.tryReceive(message)) {
            ClientFrame clientFrame;
            if (decodeClientFrame(message, clientFrame)) {
                hooks::applyInputsToEngine(clientFrame);
            } else {
                BR_LOG_WARN("bridge_server: dropped malformed client frame");
            }
        }

        // 2. Build the outgoing ServerFrame: continuous state + discrete events.
        const std::uint64_t now = nowMs();

        ServerFrame serverFrame;
        serverFrame.seq = ++sequence;
        serverFrame.time_ms = now;
        serverFrame.mercer_state = hooks::readMercerState(now);

        // Option B: publish Prototype's own camera so GTA can follow it.
        {
            float protoCam[16];
            if (hook::protoCameraXform(protoCam)) {
                for (int i = 0; i < 16; ++i) serverFrame.proto_camera_xform[i] = protoCam[i];
                const float fovRad = hook::protoCameraFov();
                if (fovRad > 0.0f) serverFrame.proto_camera_fov = fovRad * 57.29578f;
            }
        }

        GameEvent event;
        while (hooks::pollGameEvent(event)) {
            serverFrame.events.push_back(event);
        }

        // 3. Send (non-blocking; stale frames are dropped if the peer lags).
        socket_.sendText(encodeServerFrame(serverFrame));

        std::this_thread::sleep_for(std::chrono::milliseconds(kFramePumpMs));
    }

    socket_.stop();
    running_.store(false);
    BR_LOG_INFO("bridge_server: stopped");
}

}  // namespace bridge
