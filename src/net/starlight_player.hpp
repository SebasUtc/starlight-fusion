#pragma once

/**
 * starlight_player.hpp — Gestión de jugadores e interpolación visual.
 *
 * Layout fijo: índice 0 = jugador local, índices 1..3 = remotos.
 * MAX_PLAYERS = 4 (1 local + LUMA_PLAYER_MOST_EXTRA = 3).
 *
 * Cero dependencias de CRT ni Winsock: tipos POD, sin std:: ni new/delete.
 */

#include <cstdint>

namespace starlight::net {

static constexpr int MAX_PLAYERS = 4;

// ── Estructuras de datos ────────────────────────────────────────

struct Vec3f {
    float x, y, z;
};

struct PlayerData {
    uint8_t    id;
    char       name[32];
    bool       active;
    bool       world_synced; /* true tras recibir primer PLAYER_STATE con coordenadas */
    Vec3f      current_pos;
    Vec3f      current_rot;
    Vec3f      target_pos;
    Vec3f      target_rot;
    Vec3f      velocity;          /* velocidad interpolada (mVelocity del actor) */
    Vec3f      target_velocity;   /* velocidad del último paquete recibido */
    int32_t    action;
    int32_t    flags;
    int32_t    anim_state;        /* 0=idle, 1=corriendo, 2=cae */
    /* Replicación directa de animación: nombre BCK activo del emisor,
     * pesos de blend y estado de suelo. */
    char       anim_name[48];
    float      anim_weights[4];
    uint8_t    on_ground;
    /* ── Refinamiento visual (fase 2) ── */
    char       group_name[48];      /* nombre del grupo de animación real */
    float      anim_rate;           /* velocidad de animación (FrameCtrl.mRate) */
    float      anim_frame;          /* frame actual (FrameCtrl.mFrame) */
    uint8_t    walk_speed_index;    /* Mario.mTargetWalkSpeedIndex */
    Vec3f      front_vec;           /* Mario.mFrontVec (orientación 3D) */
    Vec3f      head_vec;            /* Mario.mHeadVec */
    Vec3f      jump_vec;            /* Mario.mJumpVec (isRising del puppet) */
    float      basemtx_rot[9];      /* rotación 3x3 de MarioActor::mBaseMtx */
    uint8_t    jumping;             /* bit Mario::MovementStates.jumping */
    /* Bits hipDrop/wallJump/squat del emisor: el receptor los escribe en
     * el puppet para que su controlMain no cancele ground pound, wall
     * jump ni backflip (squat). */
    uint8_t    hip_drop;            /* bit Mario::MovementStates.hipDrop */
    uint8_t    wall_jump;           /* bit Mario::MovementStates.wallJump */
    uint8_t    squat;               /* bit Mario::MovementStates.squat */
    uint32_t   trample_seq;         /* evento "me saltaron encima" (contador) */
    uint8_t    trample_target;      /* slot del puppet que recibió el pisotón */
    uint32_t   last_seen;
};

/* Datos de animación que el jugador local registra cada frame (los
 * empaqueta send_local_state en el PacketPlayerState). */
struct LocalAnimData {
    char     anim_name[48];       /* nombre BCK (respaldo) */
    char     group_name[48];      /* nombre del grupo (preferido para changeAnimation) */
    float    anim_weights[4];     /* pesos de blend del XanimePlayer */
    float    anim_rate;           /* FrameCtrl.mRate del emisor */
    float    anim_frame;          /* FrameCtrl.mFrame del emisor */
    uint8_t  on_ground;           /* bit onGround de mMovementStates */
    uint8_t  walk_speed_index;    /* Mario.mTargetWalkSpeedIndex */
    uint8_t  jumping;             /* bit jumping de mMovementStates */
    uint8_t  hip_drop;            /* bit hipDrop de mMovementStates */
    uint8_t  wall_jump;           /* bit wallJump de mMovementStates */
    uint8_t  squat;               /* bit squat de mMovementStates */
    uint32_t trample_seq;         /* evento "me saltaron encima" (contador) */
    uint8_t  trample_target;      /* slot del puppet que recibió el pisotón */
    Vec3f    front_vec;           /* Mario.mFrontVec */
    Vec3f    head_vec;            /* Mario.mHeadVec */
    Vec3f    jump_vec;            /* Mario.mJumpVec */
    float    basemtx_rot[9];      /* rotación 3x3 de MarioActor::mBaseMtx */
};

struct InterpolationConfig {
    float lerp_speed = 8.0f;
    float timeout_ms = 3000;
    float snap_threshold = 400.0f;
};

// ── API pública ─────────────────────────────────────────────────

/**
 * Inicializar el sistema de jugadores.
 */
void player_init(const InterpolationConfig& config);

/**
 * Liberar recursos.
 */
void player_cleanup();

/**
 * Registrar al jugador local con el nombre dado.
 * El local siempre reside en el índice 0.
 * @param id  ID del jugador local (0=host, 1-3=cliente).
 * @param name Nombre del jugador.
 */
void player_register_local(uint8_t id, const char* name);

/**
 * Actualizar jugador remoto desde un paquete PLAYER_STATE recibido.
 */
void player_update_remote(const struct PacketPlayerState* pkt);

/**
 * Registrar un jugador remoto tras recibir JOIN_ACK.
 * @param id  player_id asignado por el servidor.
 * @param name nombre del jugador.
 */
void player_update_remote_join(uint8_t id, const char* name);

/**
 * Marcar al jugador local como inactivo (desconexión).
 */
void player_mark_inactive();

/**
 * Actualizar acción/flags del jugador local.
 */
void player_set_action(int32_t action, int32_t flags);

/**
 * Establecer posición y rotación del jugador local (origen).
 */
void player_set_local_state(const Vec3f& pos, const Vec3f& rot);

/**
 * Establecer la velocidad del jugador local (LiveActor.mVelocity).
 */
void player_set_local_velocity(const Vec3f& vel);

/**
 * Obtener la velocidad interpolada del jugador local.
 */
void player_get_local_velocity(Vec3f& out);

/**
 * Establecer el estado de animación del jugador local
 * (0=idle, 1=corriendo, 2=cae).
 */
void player_set_local_anim(int32_t anim_state);

/**
 * Registrar los datos de animación directa del jugador local
 * (nombre BCK + grupo, pesos, rate, suelo, jumping, orientación).
 * send_local_state los vuelca en el PacketPlayerState.
 */
void player_set_local_anim_data(const LocalAnimData& data);

/**
 * Resetear world_synced de todos los jugadores (transición de escena:
 * los actores remotos quedaron obsoletos y deben recrearse).
 */
void player_reset_world_sync();

/**
 * Obtener posición interpolada actual del jugador local.
 */
void player_get_local_pos(Vec3f& out);

/**
 * Obtener rotación interpolada actual del jugador local.
 */
void player_get_local_rot(Vec3f& out);

/**
 * Interpolar la posición/rotación de todos los jugadores remotos.
 * Se llama una vez por frame.
 *
 * @param delta_time Tiempo en segundos desde el frame anterior.
 */
void player_update_interpolation(float delta_time);

/**
 * Buscar un jugador por ID.
 * @return puntero al PlayerData o nullptr.
 */
PlayerData* player_get(uint8_t id);

/**
 * Contar jugadores activos (incluyendo el local en índice 0).
 */
uint8_t player_count_active();

/**
 * Obtener el índice (slot) donde se registró el jugador local.
 * Útil para omitir el jugador local en bucles de actores remotos.
 * @return Índice del slot (0..MAX_PLAYERS-1) o -1 si no registrado.
 */
int player_get_local_slot();

/**
 * Obtener el ID del jugador local.
 * Útil para omitir el jugador local en bucles de actores remotos.
 * @return ID del jugador local (0 = host, 1..3 = clientes).
 */
uint8_t player_get_local_id();

/**
 * Marcar un jugador remoto específico como inactivo (por desconexión).
 */
void player_mark_remote_inactive(uint8_t id);

} // namespace starlight::net
