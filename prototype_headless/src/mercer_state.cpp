#include "mercer_state.hpp"

#include <cmath>

#include "log.hpp"
#include "math.hpp"

namespace bridge {
namespace {

constexpr float kFixedDt = 1.0f / 60.0f;
constexpr float kWalkSpeed = 2.5f;
constexpr float kSprintSpeed = 6.5f;
constexpr size_t kMaxQueuedEvents = 32;

}  // namespace

MercerEntity::MercerEntity() { reset(); }

void MercerEntity::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    seeded_ = false;
    position_ = {0.0f, 0.0f, 0.0f};
    velocity_ = {0.0f, 0.0f, 0.0f};
    heading_ = 0.0f;
    pitch_ = 0.0f;
    anim_ = "move_m@idle:idle";
    attackPrev_ = false;
    events_.clear();
}

void MercerEntity::applyInputs(const ClientFrame& frame) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (!frame.active) {
        // Mercer mode is off: keep tracking the host ped's transform so the
        // published position is never a stale origin. Movement is frozen.
        if (frame.player_pos.x != 0.0f || frame.player_pos.y != 0.0f || frame.player_pos.z != 0.0f) {
            position_ = frame.player_pos;
            heading_ = frame.player_heading;
        }
        velocity_ = {0.0f, 0.0f, 0.0f};
        seeded_ = true;
        return;
    }

    if (!seeded_) {
        // First active frame: adopt the host ped's transform so subsequent
        // movement is relative to where the player actually is.
        position_ = frame.player_pos;
        heading_ = frame.player_heading;
        pitch_ = frame.camera.rot[0];
        velocity_ = {0.0f, 0.0f, 0.0f};
        seeded_ = true;
        BR_LOG_INFO("mercer: seeded at (%.1f, %.1f, %.1f) heading %.1f",
                    position_.x, position_.y, position_.z, heading_);
    }

    // Facing follows the gameplay camera yaw (GTA degrees: 0 = +Y, clockwise).
    heading_ = frame.camera.rot[2];
    pitch_ = clampf(frame.camera.rot[0], -80.0f, 80.0f);

    const float h = heading_ * kDeg2Rad;
    const float moveForward = frame.inputs.move_vector.y;
    const float moveStrafe = frame.inputs.move_vector.x;
    const float speed = frame.inputs.sprint ? kSprintSpeed : kWalkSpeed;

    // forward = (-sin h, cos h); right = (cos h, sin h)
    const float fx = -std::sin(h);
    const float fy = std::cos(h);
    const float rx = std::cos(h);
    const float ry = std::sin(h);

    float vx = fx * moveForward + rx * moveStrafe;
    float vy = fy * moveForward + ry * moveStrafe;
    float magnitude = std::sqrt(vx * vx + vy * vy);
    if (magnitude > 1.0f) {
        vx /= magnitude;
        vy /= magnitude;
        magnitude = 1.0f;
    }

    velocity_ = {vx * speed, vy * speed, 0.0f};

    // Horizontal integration only; the host owns vertical collision/ground.
    position_.x += velocity_.x * kFixedDt;
    position_.y += velocity_.y * kFixedDt;

    // Animation selection.
    if (frame.inputs.attack) {
        anim_ = "combat_striker:attack";
    } else if (frame.inputs.sprint && magnitude > 0.1f) {
        anim_ = "move_m@run:run";
    } else if (magnitude > 0.1f) {
        anim_ = "move_m@walk:walk";
    } else {
        anim_ = "move_m@idle:idle";
    }

    // MELEE events come from the XInput hook (Mercer's real attack buttons), not from this
    // simulated stand-in - emitting here too doubled every hit.
    attackPrev_ = frame.inputs.attack;
}

MercerEntity::Snapshot MercerEntity::read() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Snapshot snapshot;
    snapshot.position = position_;
    snapshot.velocity = velocity_;
    snapshot.heading = heading_;
    snapshot.pitch = pitch_;
    snapshot.anim = anim_;
    snapshot.flags = kMercerGrounded;
    if (velocity_.x != 0.0f || velocity_.y != 0.0f) {
        snapshot.flags |= kMercerSprinting;  // refined once sprint state is tracked
    }
    return snapshot;
}

bool MercerEntity::popEvent(GameEvent& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (events_.empty()) return false;
    out = events_.front();
    events_.pop_front();
    return true;
}

void MercerEntity::pushEvent(const GameEvent& event) {
    std::lock_guard<std::mutex> lock(mutex_);
    pushEventLocked(event);
}

void MercerEntity::pushEventLocked(const GameEvent& event) {
    if (events_.size() >= kMaxQueuedEvents) events_.pop_front();
    events_.push_back(event);
}

}  // namespace bridge
