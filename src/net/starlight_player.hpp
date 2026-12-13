#pragma once

/**
 * starlight_player.hpp — Gestión de jugadores e interpolación visual.
 *
 * Cada jugador remoto tiene current_pos/rot (interpola) y
 * target_pos/rot (último paquete recibido). LERP cada frame.
 */

#include <winsock2.h>
#include <cstdint>

namespace starlight::net {

struct PacketPlayerState;

struct Vec3f {
    float x, y, z;
};

struct PlayerData {
    uint8_t    id;
    char       name[32];
    bool       active;
    Vec3f      current_pos;
    Vec3f      current_rot;
    Vec3f      target_pos;
    Vec3f      target_rot;
    int32_t    action;
    int32_t    flags;
    uint32_t   last_seen;
    sockaddr_in peer;
};

struct InterpolationConfig {
    float lerp_speed = 8.0f;
    float timeout_ms = 3000;
    float snap_threshold = 400.0f;
};

void player_init(const InterpolationConfig& config);
void player_cleanup();
void player_register_local(const char* name);
void player_update_remote(const PacketPlayerState* pkt);
void player_update_remote_join(uint8_t id, const char* name);
void player_mark_inactive();
void player_set_action(int32_t action, int32_t flags);
void player_set_local_state(const Vec3f& pos, const Vec3f& rot);
void player_get_local_pos(Vec3f& out);
void player_get_local_rot(Vec3f& out);
PlayerData* player_get(uint8_t id);
uint8_t player_count_active();

} // namespace starlight::net
