#pragma once

// Arena's network types (plan sections 6.3, 7 and 10): the player and rules profiles, the
// lobby commands and the match events, registered with SW_NETWORK_TYPES.

#include <Multiplayer/Replication.h>

#include <cstdint>

namespace shockwave::net {
class ReplicationRegistry;
}

namespace arena {

inline constexpr uint16_t kRequestTeam = 32;   // {team u8}, while the round is waiting
inline constexpr uint16_t kReadyToPlay = 33;   // {ready u8}, while the round is waiting
inline constexpr uint16_t kRequestRoundRestart = 34;   // {}, host only, after the round
// Events (host to everyone), plan 10.1. Field order is the payload's.
inline constexpr uint16_t kShotResolved = 32;   // shooter, life, input tick, ordinal, origin, end, victim, damage
inline constexpr uint16_t kPlayerDied = 33;   // victim, life, killer, respawn tick
inline constexpr uint16_t kRoundChanged = 34;   // round serial, phase, winning team (255 none)
inline constexpr const char* kNetPlayerPrefab = "Prefabs/Net Player.swprefab";

void registerNetworkTypes(shockwave::net::ReplicationRegistry& registry);
// A fighter's aim in an arena.player.v1 state (the kill cam's view, RP3): fields 5 and 6,
// after the five pose fields (ArenaNetwork.cpp's PlayerField).
inline void playerAim(const shockwave::net::ProfileValue& value, float& yaw, float& pitch) {
    yaw = value.fields[5].f[0];
    pitch = value.fields[6].f[0];
}

}   // namespace arena
