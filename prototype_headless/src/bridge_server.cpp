#include "bridge_server.hpp"

#include <chrono>
#include <thread>

#include "clock.hpp"
#include "hooks.hpp"
#include "log.hpp"
#include "prototype_d3d9.hpp"
#include "prototype_hook.hpp"
#include "protocol.hpp"

namespace bridge {

namespace {

constexpr int kFramePumpMs = 16;  // ~60 Hz like the host game loop
// Watchdog: a host that was driving Mercer and then sends nothing for this long (GTA closed,
// crashed or stalled) is treated as inactive, so Mercer doesn't keep running on its last stick.
constexpr std::uint64_t kHostSilentMs = 1000;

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

    // A review, 11-29: a busy port used to end run() here, and with it this thread, so the D3D device
    // (hooked from readMercerState below) was never hooked either. Now the loop runs regardless and the
    // listener is retried with backoff (1 s doubling to 30 s); until then nothing is sent or received.
    bool listening = socket_.start();
    std::uint64_t listenBackoffMs = 1000;
    std::uint64_t nextListenMs = nowMs() + listenBackoffMs;
    if (!listening) {
        BR_LOG_ERROR("bridge_server: failed to start websocket server; retrying in the background");
    }
    running_.store(true);

    uint64_t sequence = 0;
    ClientFrame lastClientFrame;
    std::uint64_t lastClientMs = 0;
    bool hostDriving = false;

    while (running_.load()) {
        if (!listening && nowMs() >= nextListenMs) {
            listening = socket_.start();
            if (listening) {
                BR_LOG_INFO("bridge_server: websocket server started on retry");
            } else {
                listenBackoffMs = listenBackoffMs * 2 < 30000 ? listenBackoffMs * 2 : 30000;
                nextListenMs = nowMs() + listenBackoffMs;
            }
        }
        // 1. Ingest all pending host frames.
        std::string message;
        while (socket_.tryReceive(message)) {
            ClientFrame clientFrame;
            if (decodeClientFrame(message, clientFrame)) {
                hooks::applyInputsToEngine(clientFrame);
                lastClientFrame = clientFrame;
                lastClientMs = nowMs();
                hostDriving = clientFrame.active;
            } else {
                BR_LOG_WARN("bridge_server: dropped malformed client frame");
            }
        }

        // 2. Build the outgoing ServerFrame: continuous state + discrete events.
        const std::uint64_t now = nowMs();

        // Same path as F7 off: clears the forwarded stick and the camera flags, keeps the
        // last projection. The next active frame from GTA resumes normally.
        if (hostDriving && now - lastClientMs > kHostSilentMs) {
            hostDriving = false;
            lastClientFrame.active = false;
            hooks::applyInputsToEngine(lastClientFrame);
            BR_LOG_WARN("bridge_server: host silent for %llu ms - released Mercer's controls",
                        static_cast<unsigned long long>(now - lastClientMs));
        }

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

        serverFrame.guest_void = hook::guestVoidFloor(serverFrame.guest_floor_y);
        serverFrame.world_rev_seen = hook::worldFeedRev();
        {
            std::int32_t rows[people::kMax][11];
            const std::size_t count = hook::collectPeople(rows, people::kMax);
            serverFrame.people.resize(count);
            for (std::size_t i = 0; i < count; ++i)
                for (int k = 0; k < 11; ++k) serverFrame.people[i][k] = rows[i][k];
        }
        serverFrame.disguise = hook::disguiseNow();
        serverFrame.health = hook::healthNow();
        serverFrame.proto_paused = hook::enginePaused();
        hook::skeletonNow(serverFrame.skeleton);
        hook::posedNow(serverFrame.posed);
        hook::turnedNow(serverFrame.turned);
        hook::cutNow(serverFrame.cut);
        hook::gunNow(serverFrame.gun, serverFrame.guns_lying);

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
