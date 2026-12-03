#include "scene_light.hpp"

#include <atomic>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "log.hpp"
#include "main.h"
#include "natives.h"

namespace bridge {
namespace scenelight {
namespace {

constexpr wchar_t kName[] = L"Local\\ProtoGtaLighting";
constexpr std::uint64_t kSampleEveryMs = 250;   // the clock and the weather move slowly
constexpr std::uint64_t kLogEveryMs = 10000;

HANDLE g_map = nullptr;
Block* g_view = nullptr;
std::uint64_t g_lastSampleMs = 0;
std::uint64_t g_lastLogMs = 0;
std::uint32_t g_seq = 0;
std::atomic<bool> g_hideGuest{false};   // set from the script thread and from main.cpp's pause watch

// What each of GTA's weathers does to the light, as three amounts 0..1. These are
// the bridge's own estimates (no GTA timecycle data is read): how much the sky's
// direct sun is taken away (cloud), how much haze flattens it (fog), and snow
// (a bright, cold ground). Unknown weathers count as lightly clouded.
struct WeatherLight {
    const char* name;
    float cloud, fog, snow;
    Hash hash;
};
WeatherLight g_weathers[] = {
    {"EXTRASUNNY", 0.00f, 0.00f, 0.0f, 0}, {"CLEAR", 0.10f, 0.00f, 0.0f, 0},
    {"NEUTRAL", 0.20f, 0.05f, 0.0f, 0},    {"SMOG", 0.30f, 0.35f, 0.0f, 0},
    {"FOGGY", 0.50f, 1.00f, 0.0f, 0},      {"CLOUDS", 0.50f, 0.05f, 0.0f, 0},
    {"OVERCAST", 0.80f, 0.15f, 0.0f, 0},   {"CLEARING", 0.60f, 0.10f, 0.0f, 0},
    {"RAIN", 0.90f, 0.25f, 0.0f, 0},       {"THUNDER", 1.00f, 0.30f, 0.0f, 0},
    {"SNOW", 0.80f, 0.20f, 1.0f, 0},       {"BLIZZARD", 1.00f, 0.70f, 1.0f, 0},
    {"SNOWLIGHT", 0.60f, 0.10f, 0.6f, 0},  {"XMAS", 0.50f, 0.10f, 1.0f, 0},
    {"HALLOWEEN", 0.90f, 0.60f, 0.0f, 0},
};
bool g_hashesReady = false;

void hashWeathers() {
    if (g_hashesReady) return;
    for (WeatherLight& w : g_weathers)
        w.hash = GAMEPLAY::GET_HASH_KEY(const_cast<char*>(w.name));
    g_hashesReady = true;
}

const WeatherLight* findWeather(Hash h) {
    for (const WeatherLight& w : g_weathers)
        if (w.hash == h) return &w;
    return nullptr;
}

void weatherAmounts(Hash h, float& cloud, float& fog, float& snow) {
    if (const WeatherLight* w = findWeather(h)) {
        cloud = w->cloud;
        fog = w->fog;
        snow = w->snow;
    } else {
        cloud = 0.3f;
        fog = 0.1f;
        snow = 0.0f;
    }
}

const char* weatherName(Hash h) {
    const WeatherLight* w = findWeather(h);
    return w != nullptr ? w->name : "?";
}

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

}  // namespace

void initialize() {
    if (g_view != nullptr) return;
    g_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                               static_cast<DWORD>(sizeof(Block)), kName);
    if (g_map == nullptr) {
        BR_LOG_WARN("[light] CreateFileMapping failed (err=%lu)", GetLastError());
        return;
    }
    g_view = static_cast<Block*>(MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)));
    if (g_view == nullptr) {
        BR_LOG_WARN("[light] MapViewOfFile failed (err=%lu)", GetLastError());
        CloseHandle(g_map);
        g_map = nullptr;
        return;
    }
    std::memset(g_view, 0, sizeof(Block));
    g_view->magic = kMagic;
    g_view->version = kVersion;
    BR_LOG_INFO("[light] scene lighting block ready (v%u, %u bytes)", kVersion,
                static_cast<unsigned>(sizeof(Block)));
}

void update() {
    if (g_view == nullptr) return;
    const std::uint64_t now = GetTickCount64();
    if (now - g_lastSampleMs < kSampleEveryMs) return;
    g_lastSampleMs = now;
    hashWeathers();

    Block b;
    std::memset(&b, 0, sizeof(b));
    b.magic = kMagic;
    b.version = kVersion;
    b.timestamp_ms = static_cast<std::int64_t>(now);

    const int hours = TIME::GET_CLOCK_HOURS();
    const int minutes = TIME::GET_CLOCK_MINUTES();
    b.clock_hours = static_cast<float>(hours) + static_cast<float>(minutes) / 60.0f;

    // The weather is a blend while GTA moves from one weather to the next.
    Any prev = 0, next = 0;
    float mix = 0.0f;
    GAMEPLAY::_GET_WEATHER_TYPE_TRANSITION(&prev, &next, &mix);
    if (prev == 0 && next == 0) {
        prev = next = GAMEPLAY::_GET_CURRENT_WEATHER_TYPE();
        mix = 0.0f;
    }
    mix = clamp01(mix);
    float c0, f0, s0, c1, f1, s1;
    weatherAmounts(static_cast<Hash>(prev), c0, f0, s0);
    weatherAmounts(static_cast<Hash>(next), c1, f1, s1);
    b.cloud = c0 + (c1 - c0) * mix;
    b.fog = f0 + (f1 - f0) * mix;
    b.snow = s0 + (s1 - s0) * mix;
    b.weather_prev = static_cast<std::uint32_t>(prev);
    b.weather_next = static_cast<std::uint32_t>(next);
    b.weather_mix = mix;
    // GET_RAIN_LEVEL returns a float; this SDK declares it as Any.
    b.rain = clamp01(invoke<float>(0x96695E368AD855F3));

    // In takeover the (hidden) player ped is kept where Mercer is, so its interior is his.
    const Ped ped = PLAYER::PLAYER_PED_ID();
    if (ped != 0 && ENTITY::DOES_ENTITY_EXIST(ped))
        b.interior = INTERIOR::GET_INTERIOR_FROM_ENTITY(ped) != 0 ? 1 : 0;

    // GTA's sun, from its clock: a sun path for Los Santos' latitude (34 N) in summer (declination
    // +15) - the bridge's own model, not read from GTA's timecycle. gta_sun.txt "<degrees> [<elevation
    // scale>]" turns it about the vertical / scales its height, to match GTA's own shadows (read 1 Hz).
    static float azOffset = 0.0f, elScale = 1.0f;
    static std::uint64_t sunReadMs = 0;
    if (now - sunReadMs >= 1000) {
        sunReadMs = now;
        azOffset = 0.0f;
        elScale = 1.0f;
        if (FILE* f = std::fopen("gta_sun.txt", "r"); f != nullptr) {
            float a = 0.0f, e = 1.0f;
            const int got = std::fscanf(f, "%f %f", &a, &e);
            std::fclose(f);
            if (got >= 1) azOffset = a;
            if (got >= 2 && e > 0.0f) elScale = e;
        }
    }
    {
        constexpr float kDeg = 0.01745329f;
        const float lat = 34.0f * kDeg, dec = 15.0f * kDeg;
        const float ha = (b.clock_hours - 12.0f) * 15.0f * kDeg;
        float east = -std::cos(dec) * std::sin(ha);
        float north = std::sin(dec) * std::cos(lat) - std::cos(dec) * std::sin(lat) * std::cos(ha);
        float up = std::sin(dec) * std::sin(lat) + std::cos(dec) * std::cos(lat) * std::cos(ha);
        const float ca = std::cos(azOffset * kDeg), sa = std::sin(azOffset * kDeg);
        const float e2 = east * ca - north * sa, n2 = east * sa + north * ca;
        up *= elScale;
        const float len = std::sqrt(e2 * e2 + n2 * n2 + up * up);
        b.sun_dir[0] = e2 / len;
        b.sun_dir[1] = n2 / len;
        b.sun_dir[2] = up / len;
        const float sunUp = clamp01((b.sun_dir[2] - 0.03f) / 0.12f);   // fades in over the first ~9 degrees
        b.sun_shadow = sunUp * (1.0f - 0.85f * b.cloud) * (1.0f - 0.5f * b.fog) * (1.0f - 0.5f * b.rain) * (b.interior != 0 ? 0.0f : 1.0f);
    }

    b.valid = 1;
    b.hide_guest = g_hideGuest.load() ? 1u : 0u;
    b.seq = ++g_seq;
    std::memcpy(g_view, &b, sizeof(b));

    if (now - g_lastLogMs >= kLogEveryMs) {
        g_lastLogMs = now;
        BR_LOG_INFO("[light] clock %02d:%02d, weather %s -> %s (%.2f): cloud %.2f fog %.2f snow %.2f "
                    "rain %.2f, interior %d; sun (%.2f %.2f %.2f) shadow %.2f",
                    hours, minutes, weatherName(static_cast<Hash>(prev)),
                    weatherName(static_cast<Hash>(next)), mix, b.cloud, b.fog, b.snow, b.rain,
                    b.interior, b.sun_dir[0], b.sun_dir[1], b.sun_dir[2], b.sun_shadow);
    }
}

void setHideGuest(bool hide) {
    g_hideGuest.store(hide);
    if (g_view == nullptr) return;
    *reinterpret_cast<volatile std::uint32_t*>(&g_view->hide_guest) = hide ? 1u : 0u;
    // GTA's pause menu stops the script, and with it update(): the compositor honours the flag only while the block
    // is fresh, so the pause watch keeps the time stamp going.
    if (hide) *reinterpret_cast<volatile std::int64_t*>(&g_view->timestamp_ms) = static_cast<std::int64_t>(GetTickCount64());
}

bool clockHours(float& out_hours) {
    if (g_view == nullptr || g_view->valid == 0) return false;
    out_hours = g_view->clock_hours;
    return true;
}

void shutdown() {
    if (g_view != nullptr) {
        UnmapViewOfFile(g_view);
        g_view = nullptr;
    }
    if (g_map != nullptr) {
        CloseHandle(g_map);
        g_map = nullptr;
    }
}

}  // namespace scenelight
}  // namespace bridge
