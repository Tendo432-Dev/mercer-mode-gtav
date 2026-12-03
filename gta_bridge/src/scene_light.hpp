/*
 * scene_light.hpp
 * -----------------------------------------------------------------------------
 * GTA-side scene lighting block for the compositor's lighting passthrough.
 *
 * The GTA bridge publishes, in the named shared block "Local\\ProtoGtaLighting",
 * what GTA's script API says about the light Mercer stands in: the clock (time of
 * day), the weather (blended over a weather transition, reduced to cloud / fog /
 * snow amounts), the rain level, and whether the player ped (Mercer's place in
 * takeover) is inside an interior.
 *
 * ProtoCompositor.asi reads it (gta_compositor/src/addon.cpp) and hands it to
 * ProtoPassthrough.fx as a "clock prior" for relighting Mercer's guest colour; the
 * shader fuses it with its own measurement of GTA's picture around him. It is a
 * separate block (not a field of Local\\ProtoGtaPlacement) so a compositor and a
 * plugin of different builds still work together: a missing block = no prior.
 *
 * Both writer and reader are in the GTA process. GTA's natives are only called on
 * the script thread (update() from ScriptMain), at most 4 times a second.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace bridge {
namespace scenelight {

constexpr std::uint32_t kMagic = 0x4C544750u;  // 'PGTL'
constexpr std::uint32_t kVersion = 2;

// 80 bytes, little-endian. Must match gta_compositor/src/addon.cpp LightingBlock.
struct Block {
    std::uint32_t magic;         // 0
    std::uint32_t version;       // 4
    std::int64_t timestamp_ms;   // 8   GetTickCount64 of the last update
    float clock_hours;           // 16  GET_CLOCK_HOURS + GET_CLOCK_MINUTES / 60, 0..24
    float cloud;                 // 20  0 = clear sky .. 1 = overcast / storm (weather table)
    float fog;                   // 24  0 .. 1 (weather table)
    float snow;                  // 28  0 .. 1 (weather table)
    float rain;                  // 32  GET_RAIN_LEVEL, 0 .. 1
    std::int32_t interior;       // 36  1 = the player ped is inside an interior
    std::uint32_t weather_prev;  // 40  weather hash the transition comes from
    std::uint32_t weather_next;  // 44  weather hash it goes to
    float weather_mix;           // 48  0 = all prev .. 1 = all next
    std::int32_t valid;          // 52  1 once a full sample was taken
    std::uint32_t seq;           // 56  goes up with every update
    std::uint32_t hide_guest;    // 60  1 = draw nothing of Prototype (GTA's pause menu is up); written at once
    // v2 - Mercer's shadow (the human, 11-28: "I want to be able to see his shadow ... do it with the
    // lighting passthrough"): the way to GTA's sun and how hard a shadow it casts.
    float sun_dir[3];            // 64  unit vector towards the sun, GTA world (x east, y north, z up)
    float sun_shadow;            // 76  0 = no sun shadow (night, overcast, inside) .. 1 = clear sky, sun up
};

static_assert(sizeof(Block) == 80, "scenelight::Block layout must stay 80 bytes");

void initialize();
// Samples GTA's clock / weather / interior (throttled to 4 Hz) and publishes the
// block. Call every script tick; no-op until initialize() succeeded.
void update();
void shutdown();
// GTA's clock as of the last sample (hours 0..24), for ClientFrame.clock_hours. False before
// the first sample.
bool clockHours(float& out_hours);
// GTA's pause menu: the compositor draws nothing of Prototype while this is set (Block.hide_guest). Any thread;
// while set, each call also refreshes the block's time stamp (the script, and update(), stop in GTA's pause menu).
void setHideGuest(bool hide);

}  // namespace scenelight
}  // namespace bridge
