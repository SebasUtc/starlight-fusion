#include "starlight_player.hpp"
#include "starlight_transport.hpp"
#include "starlight_protocol.hpp"

#include <cstdio>
#include <cstring>
#include <cmath>

namespace starlight::net {

// ── Estado global ──────────────────────────────────────────────────

static PlayerData g_players[4] = {};
static InterpolationConfig g_interp_config{};
static bool g_init = false;

// ── Utilidades ─────────────────────────────────────────────────────

static float clamp01(float v) {
    return (v < 0.0f) ? 0.0f : (v > 1.0f) ? 1.0f : v;
}

static Vec3f lerp(const Vec3f& a, const Vec3f& b, float t) {
    const float ct = 1.0f - t;
    return { a.x * ct + b.x * t,
             a.y * ct + b.y * t,
             a.z * ct + b.z * t };
}

// ── Inicialización ────────────────────────────────────────────────

void player_init(const InterpolationConfig& config) {
    g_interp_config = config;
    g_init = true;

    // Limpiar tabla.
    memset(g_players, 0, sizeof(g_players));

    // Jugador local (índice 0) siempre activo.
    g_players[0].id = 0;
    g_players[0].active = true;
    g_players[0].last_seen = monotonic_ms();
    ::strcpy(g_players[0].name, "Local");
}

void player_cleanup() {
    g_init = false;
    memset(g_players, 0, sizeof(g_players));
}

// ── Registro de jugadores ─────────────────────────────────────────

void player_register_local(const char* name) {
    if (!g_init) return;
    if (name) {
        ::strncpy(g_players[0].name, name, sizeof(g_players[0].name) - 1);
        g_players[0].name[sizeof(g_players[0].name) - 1] = '\0';
    }
}

void player_update_remote_join(uint8_t id, const char* name) {
    if (!g_init || id == 0 || id > 3) return;

    auto* p = &g_players[id];
    p->id = id;
    p->active = true;
    p->last_seen = monotonic_ms();

    if (name) {
        ::strncpy(p->name, name, sizeof(p->name) - 1);
        p->name[sizeof(p->name) - 1] = '\0';
    } else {
        ::snprintf(p->name, sizeof(p->name), "Player%d", id);
    }

    ::printf("[Starlight] Jugador %s (ID=%u) unido.\n", p->name, id);
}

// ── Actualización remota con interpolación ────────────────────────

void player_update_remote(const PacketPlayerState* pkt) {
    if (!g_init || !pkt || pkt->player_id == 0) return;

    uint8_t id = pkt->player_id;
    if (id > 3) return;

    auto* p = &g_players[id];
    if (!p->active) return; // No registrado aún.

    // Guardar objetivo.
    p->target_pos = { pkt->pos_x, pkt->pos_y, pkt->pos_z };
    p->target_rot = { pkt->rot_pitch, pkt->rot_yaw, pkt->rot_roll };
    p->action = pkt->action;
    p->flags = pkt->flags;
    p->last_seen = monotonic_ms();
}

// ── Marcado de inactivos ──────────────────────────────────────────

void player_mark_inactive() {
    if (!g_init) return;

    uint32_t now = monotonic_ms();
    for (int i = 1; i < 4; ++i) {
        auto* p = &g_players[i];
        if (p->active && (now - p->last_seen > g_interp_config.timeout_ms)) {
            p->active = false;
            ::printf("[Starlight] Jugador %s (ID=%u) desconectado por timeout.\n",
                     p->name, p->id);
        }
    }
}

// ── Estado local ──────────────────────────────────────────────────

void player_set_action(int32_t action, int32_t flags) {
    if (!g_init) return;
    g_players[0].action = action;
    g_players[0].flags = flags;
}

void player_set_local_state(const Vec3f& pos, const Vec3f& rot) {
    if (!g_init) return;
    g_players[0].current_pos = pos;
    g_players[0].current_rot = rot;
}

void player_get_local_pos(Vec3f& out) {
    if (!g_init) { out = {0, 0, 0}; return; }
    out = g_players[0].current_pos;
}

void player_get_local_rot(Vec3f& out) {
    if (!g_init) { out = {0, 0, 0}; return; }
    out = g_players[0].current_rot;
}

// ── Búsqueda y conteo ─────────────────────────────────────────────

PlayerData* player_get(uint8_t id) {
    if (!g_init || id > 3) return nullptr;
    return &g_players[id];
}

uint8_t player_count_active() {
    if (!g_init) return 0;
    uint8_t count = 0;
    for (int i = 0; i < 4; ++i) {
        if (g_players[i].active) count++;
    }
    return count;
}

// ── Interpolación por frame (LLAMAR DESDE NEBULA FRAME) ───────────

/**
 * starlight_player_frame — Actualiza la interpolación visual de todos
 * los jugadores remotos. Debe llamarse cada frame antes del renderizado.
 *
 * Almacena current_pos/rot como posición visual y target_pos/rot como
 * última posición recibida por red. Se aplica LERP entre ambos.
 */
void starlight_player_frame() {
    if (!g_init) return;

    uint32_t now = monotonic_ms();

    for (int i = 1; i < 4; ++i) {
        auto* p = &g_players[i];
        if (!p->active) continue;

        // Calcular delta de tiempo.
        float dt = 1.0f / 60.0f; // Asumir ~60 FPS del juego.
        float t = clamp01(g_interp_config.lerp_speed * dt);

        // Verificar si hay que hacer snap (salto grande).
        float dx = p->target_pos.x - p->current_pos.x;
        float dy = p->target_pos.y - p->current_pos.y;
        float dz = p->target_pos.z - p->current_pos.z;
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

        if (dist > g_interp_config.snap_threshold) {
            // Snap directo.
            p->current_pos = p->target_pos;
        } else {
            // LERP suave.
            p->current_pos = lerp(p->current_pos, p->target_pos, t);
        }

        // Rotación: LERP simple (sin corrección de wrap de euler).
        p->current_rot.x = lerp(p->current_rot, p->target_rot, t).x;
        p->current_rot.y = lerp(p->current_rot, p->target_rot, t).y;
        p->current_rot.z = lerp(p->current_rot, p->target_rot, t).z;
    }
}

} // namespace starlight::net
