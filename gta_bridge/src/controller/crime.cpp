#include "crime.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>

#include "main.h"
#include "natives.h"
#include "clock.hpp"
#include "log.hpp"

namespace bridge::crime {
namespace {

// GTA's eCrimeType values used here.
constexpr int kHitPed = 11;
constexpr int kHitCop = 12;
constexpr int kKillCop = 33;
constexpr int kKillPed = 40;

constexpr std::uint64_t kRecentMs = 60000;   // kills counted for escalation over this long
// The least wanted level for anything he does: at one star GTA's officers try to arrest an unarmed player instead of
// shooting (the human, 11-29: "id rather they just shoot for mercer mode").
constexpr int kLeast = 2;

std::deque<std::uint64_t> g_pedKills, g_copKills;

void prune(std::deque<std::uint64_t>& kills, std::uint64_t now) {
    while (!kills.empty() && now - kills.front() > kRecentMs) kills.pop_front();
}

bool isCop(int ped) {
    const int type = PED::GET_PED_TYPE(ped);
    return type == 6 || type == 27 || type == 29;
}

}  // namespace

void attacked(int ped, bool killed) {
    if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped) || PED::IS_PED_A_PLAYER(ped)) return;
    const std::uint64_t now = nowMs();
    const Player player = PLAYER::PLAYER_ID();
    const bool cop = isCop(ped);
    const int current = PLAYER::GET_PLAYER_WANTED_LEVEL(player);
    // As GTA rates them: a blow is one star (two on an officer), killing people climbs with how many in the
    // last minute, killing officers climbs faster and up to five.
    int need = kLeast;
    int type = kHitPed;
    if (cop && killed) {
        prune(g_copKills, now);
        g_copKills.push_back(now);
        need = (std::min)(5, 2 + static_cast<int>(g_copKills.size()) / 2);
        type = kKillCop;
    } else if (cop) {
        need = 2;
        type = kHitCop;
    } else if (killed) {
        prune(g_pedKills, now);
        g_pedKills.push_back(now);
        need = (std::min)(3, kLeast + static_cast<int>(g_pedKills.size()) / 5);
        type = kKillPed;
    }
    // Not REPORT_CRIME: it adds GTA's own wanted points for the crime on top (seen 11-29: a few civilians killed
    // filled the stars to five). The level is only ever raised to `need`.
    (void)type;
    if (need > current) {
        PLAYER::SET_PLAYER_WANTED_LEVEL(player, need, FALSE);
        PLAYER::SET_PLAYER_WANTED_LEVEL_NOW(player, FALSE);
        BR_LOG_INFO("[crime] he %s %s: wanted level %d -> %d", killed ? "killed" : "attacked", cop ? "an officer" : "a person",
                    current, PLAYER::GET_PLAYER_WANTED_LEVEL(player));
    }
}

}  // namespace bridge::crime
