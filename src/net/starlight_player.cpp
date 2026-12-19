/**
 * starlight_player.cpp — Gestión de jugadores e interpolación visual.
 *
 * Cero CRT: ningún new/delete, ningún std::..., ningún memset/memcpy.
 * Usa arreglos de tamaño fijo y bucles manuales.
 */

#include "net/starlight_player.hpp"
#include "net/starlight_protocol.hpp"

#include <cstdint>

namespace starlight::net {

// ── Configuración y estado global ───────────────────────────────

static InterpolationConfig s_config;
static PlayerData s_players[MAX_PLAYERS]; // máximo definido en el protocolo
[[maybe_unused]] static int s_player_count = 0;
static uint8_t s_local_player_id = 0;
static bool s_local_active = false;

// ── Helpers manuales ────────────────────────────────────────────

/** Comparar dos strings hasta null o longitud máxima. */
__attribute__((unused)) static bool str_equal(const char* a, const char* b, int max_len) {
    for (int i = 0; i < max_len; ++i) {
        if (a[i] != b[i]) return a[i] == '\0' && b[i] == '\0';
        if (a[i] == '\0' || b[i] == '\0') return false;
    }
    return true;
}

/** Copiar string con longitud máxima, terminando en null. */
static void str_copy(char* dst, const char* src, int max_len) {
    int i = 0;
    while (src[i] != '\0' && i < max_len - 1) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

/** Buscar la primera posición libre en el array de jugadores. */
static int find_free_slot() {
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (!s_players[i].active) return i;
    }
    return -1; // sin espacio
}

/** Buscar índice de jugador por ID. */
static int find_player_index(uint8_t id) {
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (s_players[i].active && s_players[i].id == id) return i;
    }
    return -1;
}

/** Interpolar un solo componente float entre from y to. */
static inline float lerp_float(float from, float to, float t) {
    return from + (to - from) * t;
}

// ── Inicialización / limpieza ───────────────────────────────────

void player_init(const InterpolationConfig& config) {
    s_config = config;
    s_local_player_id = 0;
    s_local_active = false;

    // Inicializar array manualmente (cero memset).
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        s_players[i].active = false;
        s_players[i].id = 0;
        s_players[i].name[0] = '\0';
        s_players[i].last_seen = 0;
        s_players[i].current_pos.x = 0;
        s_players[i].current_pos.y = 0;
        s_players[i].current_pos.z = 0;
        s_players[i].current_rot.x = 0;
        s_players[i].current_rot.y = 0;
        s_players[i].current_rot.z = 0;
        s_players[i].target_pos.x = 0;
        s_players[i].target_pos.y = 0;
        s_players[i].target_pos.z = 0;
        s_players[i].target_rot.x = 0;
        s_players[i].target_rot.y = 0;
        s_players[i].target_rot.z = 0;
        s_players[i].velocity.x = 0;
        s_players[i].velocity.y = 0;
        s_players[i].velocity.z = 0;
        s_players[i].target_velocity.x = 0;
        s_players[i].target_velocity.y = 0;
        s_players[i].target_velocity.z = 0;
        s_players[i].action = 0;
        s_players[i].flags = 0;
        s_players[i].anim_state = 0;
        s_players[i].anim_name[0] = '\0';
        s_players[i].anim_weights[0] = 0.0f;
        s_players[i].anim_weights[1] = 0.0f;
        s_players[i].anim_weights[2] = 0.0f;
        s_players[i].anim_weights[3] = 0.0f;
        s_players[i].on_ground = 1;
        s_players[i].group_name[0] = '\0';
        s_players[i].anim_rate = 1.0f;
        s_players[i].anim_frame = 0.0f;
        s_players[i].walk_speed_index = 0;
        s_players[i].front_vec.x = 0.0f;
        s_players[i].front_vec.y = 0.0f;
        s_players[i].front_vec.z = 0.0f;
        s_players[i].head_vec.x = 0.0f;
        s_players[i].head_vec.y = 0.0f;
        s_players[i].head_vec.z = 0.0f;
        s_players[i].jump_vec.x = 0.0f;
        s_players[i].jump_vec.y = 0.0f;
        s_players[i].jump_vec.z = 0.0f;
        for (int bi = 0; bi < 9; ++bi) {
            s_players[i].basemtx_rot[bi] = 0.0f;
        }
        s_players[i].jumping = 0;
        s_players[i].hip_drop = 0;
        s_players[i].wall_jump = 0;
        s_players[i].squat = 0;
        s_players[i].world_synced = false;
    }
    s_player_count = 0;
}

void player_cleanup() {
    // Resetear todo manualmente.
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        s_players[i].active = false;
        s_players[i].world_synced = false;
    }
    s_local_player_id = 0;
    s_local_active = false;
    s_player_count = 0;
}

// ─️─ Registro local ─────────────────────────────────────────────

void player_register_local(uint8_t id, const char* name) {
    s_local_player_id = id;
    s_local_active = true;

    PlayerData* local = &s_players[0];
    local->active = true;
    local->id = s_local_player_id;
    str_copy(local->name, name, 32);
    local->last_seen = 0; // siempre activo
}

// ── Actualización remota (desde paquetes) ───────────────────────

void player_update_remote(const PacketPlayerState* pkt) {
    if (pkt == nullptr) return;

    int idx = find_player_index(pkt->player_id);

    // Crear jugador si no existe (asíncrono tras JOIN_ACK).
    if (idx < 0) return; // debe haber sido registrado con player_update_remote_join

    PlayerData* remote = &s_players[idx];

    // Actualizar target (origen del dato).
    remote->target_pos.x = pkt->pos_x;
    remote->target_pos.y = pkt->pos_y;
    remote->target_pos.z = pkt->pos_z;

    remote->target_rot.x = pkt->rot_pitch;
    remote->target_rot.y = pkt->rot_yaw;
    remote->target_rot.z = pkt->rot_roll;

    remote->action = pkt->action;
    remote->flags = pkt->flags;
    remote->anim_state = pkt->anim_state;

    /* Animación directa: nombre BCK, pesos de blend y suelo. */
    str_copy(remote->anim_name, pkt->anim_name, 48);
    remote->anim_weights[0] = pkt->anim_weights[0];
    remote->anim_weights[1] = pkt->anim_weights[1];
    remote->anim_weights[2] = pkt->anim_weights[2];
    remote->anim_weights[3] = pkt->anim_weights[3];
    remote->on_ground = pkt->on_ground;

    /* Refinamiento visual (fase 2): grupo, rate, walk index, orientación
     * 3D y bit jumping. Se propagan tal cual; el receptor los aplica al
     * puppet cada frame. */
    str_copy(remote->group_name, pkt->group_name, 48);
    remote->anim_rate = pkt->anim_rate;
    remote->anim_frame = pkt->anim_frame;
    remote->walk_speed_index = pkt->walk_speed_index;
    remote->front_vec.x = pkt->front_x;
    remote->front_vec.y = pkt->front_y;
    remote->front_vec.z = pkt->front_z;
    remote->head_vec.x = pkt->head_x;
    remote->head_vec.y = pkt->head_y;
    remote->head_vec.z = pkt->head_z;
    remote->jump_vec.x = pkt->jump_x;
    remote->jump_vec.y = pkt->jump_y;
    remote->jump_vec.z = pkt->jump_z;
    for (int bi = 0; bi < 9; ++bi) {
        remote->basemtx_rot[bi] = pkt->basemtx_rot[bi];
    }
    remote->jumping = pkt->jumping;
    /* Bits hipDrop/wallJump/squat: se propagan tal cual; el frame loop
     * los escribe en el puppet cada frame. */
    remote->hip_drop = pkt->hip_drop;
    remote->wall_jump = pkt->wall_jump;
    remote->squat = pkt->squat;

    /* Evento trample: se copia tal cual; el frame loop compara seq y
     * target contra player_get_local_id() para el squash local. */
    remote->trample_seq = pkt->trample_seq;
    remote->trample_target = pkt->trample_target;

    /* Velocidad: actualizar target siempre; al primer paquete con
     * coordenadas, snap de current (igual que pos/rot) para que el
     * actor remoto arranque con la velocidad correcta. */
    remote->target_velocity.x = pkt->vel_x;
    remote->target_velocity.y = pkt->vel_y;
    remote->target_velocity.z = pkt->vel_z;

    remote->last_seen = 0; // se actualizará con el timestamp real

    // Snap de current solo al primer paquete (antes de sincronizar) o si la
    // distancia es enorme; si no, la interpolación por frame se encarga
    // (evita el teletransporte cada paquete).
    const bool first_sync = !remote->world_synced;
    if (pkt->pos_x != 0.0f || pkt->pos_y != 0.0f || pkt->pos_z != 0.0f) {
        remote->world_synced = true;
    }

    float dx = remote->target_pos.x - remote->current_pos.x;
    float dy = remote->target_pos.y - remote->current_pos.y;
    float dz = remote->target_pos.z - remote->current_pos.z;
    float dist_sq = dx * dx + dy * dy + dz * dz;
    if (first_sync ||
        dist_sq > s_config.snap_threshold * s_config.snap_threshold) {
        remote->current_pos = remote->target_pos;
        remote->current_rot = remote->target_rot;
    }
    remote->velocity = remote->target_velocity;
}

void player_update_remote_join(uint8_t id, const char* name) {
    int idx = find_player_index(id);
    if (idx < 0) {
        // Buscar ranura libre.
        idx = find_free_slot();
        if (idx < 0) return; // array lleno

        PlayerData* p = &s_players[idx];
        p->active = true;
        p->id = id;
        p->world_synced = false; /* No crear actor remoto hasta recibir PLAYER_STATE */
        str_copy(p->name, name, 32);
        p->last_seen = 0;
        s_player_count++;
    } else {
        PlayerData* p = &s_players[idx];
        p->world_synced = false;
        str_copy(p->name, name, 32);
    }
}

void player_mark_inactive() {
    s_local_active = false;
    /* También desincronizar al jugador local */
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        s_players[i].world_synced = false;
    }
}

void player_mark_remote_inactive(uint8_t id) {
    int idx = find_player_index(id);
    if (idx >= 0) {
        s_players[idx].active = false;
        s_players[idx].world_synced = false;
        if (s_player_count > 0) s_player_count--;
    }
}

// ── Estado local ────────────────────────────────────────────────

void player_set_action(int32_t action, int32_t flags) {
    if (!s_local_active) return;

    PlayerData* local = &s_players[0];
    if (local->active) {
        local->action = action;
        local->flags = flags;
    }
}

void player_set_local_state(const Vec3f& pos, const Vec3f& rot) {
    if (!s_local_active) return;

    PlayerData* local = &s_players[0];
    if (!local->active) return;

    local->target_pos = pos;
    local->target_rot = rot;

    // Sincronizar current inmediatamente para el jugador local.
    local->current_pos = pos;
    local->current_rot = rot;
}

void player_get_local_pos(Vec3f& out) {
    if (s_local_active && s_players[0].active) {
        out = s_players[0].current_pos;
    } else {
        out.x = out.y = out.z = 0;
    }
}

void player_get_local_rot(Vec3f& out) {
    if (s_local_active && s_players[0].active) {
        out = s_players[0].current_rot;
    } else {
        out.x = out.y = out.z = 0;
    }
}

void player_set_local_velocity(const Vec3f& vel) {
    if (!s_local_active) return;
    PlayerData* local = &s_players[0];
    if (!local->active) return;
    local->target_velocity = vel;
}

void player_get_local_velocity(Vec3f& out) {
    if (s_local_active && s_players[0].active) {
        out = s_players[0].velocity;
    } else {
        out.x = out.y = out.z = 0;
    }
}

void player_set_local_anim(int32_t anim_state) {
    if (!s_local_active) return;
    PlayerData* local = &s_players[0];
    if (local->active) {
        local->anim_state = anim_state;
    }
}

void player_set_local_anim_data(const LocalAnimData& data) {
    if (!s_local_active) return;
    PlayerData* local = &s_players[0];
    if (!local->active) return;
    str_copy(local->anim_name, data.anim_name, 48);
    str_copy(local->group_name, data.group_name, 48);
    local->anim_weights[0] = data.anim_weights[0];
    local->anim_weights[1] = data.anim_weights[1];
    local->anim_weights[2] = data.anim_weights[2];
    local->anim_weights[3] = data.anim_weights[3];
    local->on_ground = data.on_ground;
    local->anim_rate = data.anim_rate;
    local->anim_frame = data.anim_frame;
    local->walk_speed_index = data.walk_speed_index;
    local->front_vec = data.front_vec;
    local->head_vec = data.head_vec;
    local->jump_vec = data.jump_vec;
    for (int bi = 0; bi < 9; ++bi) {
        local->basemtx_rot[bi] = data.basemtx_rot[bi];
    }
    local->jumping = data.jumping;
    local->trample_seq = data.trample_seq;
    local->trample_target = data.trample_target;
    local->hip_drop = data.hip_drop;
    local->wall_jump = data.wall_jump;
    local->squat = data.squat;
}

void player_reset_world_sync() {
    /* Transición de escena: los actores remotos pertenecían a la escena
     * anterior. Forzar recreación: world_synced=false hasta recibir un
     * PLAYER_STATE nuevo. El frame loop destruirá los actores obsoletos
     * (el puntero local cambió) y volverá a hacer make(). */
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        s_players[i].world_synced = false;
    }
}

// ── Interpolación por frame ─────────────────────────────────────

void player_update_interpolation(float delta_time) {
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        PlayerData* p = &s_players[i];
        if (!p->active) continue;

        // Saltar interpolación si current ≈ target.
        float dx = p->target_pos.x - p->current_pos.x;
        float dy = p->target_pos.y - p->current_pos.y;
        float dz = p->target_pos.z - p->current_pos.z;
        float dist_sq = dx * dx + dy * dy + dz * dz;

        if (dist_sq > s_config.snap_threshold * s_config.snap_threshold) {
            // Snap si la distancia es muy grande (lag alto).
            p->current_pos = p->target_pos;
        } else {
            // Lerp normal — SIEMPRE, incl. rotación y velocidad, no solo
            // cuando hay distancia (antes la rotación quedaba congelada y
            // el actor remoto giraba a saltos).
            float t = s_config.lerp_speed * delta_time;
            if (t > 1.0f) t = 1.0f;

            if (dist_sq > 0.001f) {
                p->current_pos.x = lerp_float(p->current_pos.x, p->target_pos.x, t);
                p->current_pos.y = lerp_float(p->current_pos.y, p->target_pos.y, t);
                p->current_pos.z = lerp_float(p->current_pos.z, p->target_pos.z, t);
            }

            p->current_rot.x = lerp_float(p->current_rot.x, p->target_rot.x, t);
            p->current_rot.y = lerp_float(p->current_rot.y, p->target_rot.y, t);
            p->current_rot.z = lerp_float(p->current_rot.z, p->target_rot.z, t);

            p->velocity.x = lerp_float(p->velocity.x, p->target_velocity.x, t);
            p->velocity.y = lerp_float(p->velocity.y, p->target_velocity.y, t);
            p->velocity.z = lerp_float(p->velocity.z, p->target_velocity.z, t);
        }

        // Verificar timeout (si last_seen > 0 y pasó el umbral).
        if (p->last_seen > 0 && p->last_seen > s_config.timeout_ms) {
            // Marcar como inactivo — el frame loop llamará a player_mark_inactive.
        }
    }
}

// ── Consultas ───────────────────────────────────────────────────

PlayerData* player_get(uint8_t id) {
    int idx = find_player_index(id);
    if (idx < 0) return nullptr;
    return &s_players[idx];
}

uint8_t player_count_active() {
    int count = 0;
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (s_players[i].active) count++;
    }
    return static_cast<uint8_t>(count);
}

int player_get_local_slot() {
    /* El jugador local siempre reside en el índice 0 del array. */
    return s_local_active ? 0 : -1;
}

uint8_t player_get_local_id() {
    return s_local_player_id;
}

} // namespace starlight::net
