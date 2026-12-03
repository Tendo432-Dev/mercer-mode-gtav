/*
 * mercer_state.hpp
 * -----------------------------------------------------------------------------
 * In-memory Alex Mercer entity inside the background engine.
 *
 * Represents movement as continuous state (position + velocity + facing) seeded
 * once from the host's ped, then integrated from forwarded inputs. Vertical
 * motion is left to the host (GTA owns ground/collision) for now; the vertical
 * fields exist so jumping/falling/air-control can be added without changing the
 * message shape.
 *
 * Attacks are queued as discrete GameEvents, never as state.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

#include "protocol.hpp"

namespace bridge {

class MercerEntity {
public:
    struct Snapshot {
        Vec3 position;
        Vec3 velocity;
        float heading = 0.0f;
        float pitch = 0.0f;
        std::string anim;
        uint32_t flags = 0;
    };

    MercerEntity();

    // Advance one fixed step from the latest host frame.
    void applyInputs(const ClientFrame& frame);

    // Thread-safe read of the current state.
    Snapshot read() const;

    bool popEvent(GameEvent& out);
    void pushEvent(const GameEvent& event);
    void reset();

private:
    void pushEventLocked(const GameEvent& event);

    mutable std::mutex mutex_;
    bool seeded_ = false;
    Vec3 position_;
    Vec3 velocity_;
    float heading_ = 0.0f;
    float pitch_ = 0.0f;
    std::string anim_;
    bool attackPrev_ = false;
    std::deque<GameEvent> events_;
};

}  // namespace bridge
