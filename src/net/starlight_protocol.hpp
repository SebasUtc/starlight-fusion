#pragma once

/**
 * starlight_protocol.hpp — Definiciones y serialización de paquetes.
 *
 * PKT_JOIN, PKT_JOIN_ACK, PKT_PLAYER_STATE, PKT_KEEP_ALIVE.
 *
 * Cero dependencias de CRT ni Winsock: todos los tipos son POD
 * con alineación explícita via packed attribute.
 */

#include <cstdint>

namespace starlight::net {

// ── Tipos de paquete ────────────────────────────────────────────

enum class PacketType : uint8_t {
    JOIN         = 0x01,
    JOIN_ACK     = 0x02,
    PLAYER_STATE = 0x10,
    KEEP_ALIVE   = 0x20,
    DISCONNECT   = 0x30,
};

// ── Paquetes empaquetados ───────────────────────────────────────

#pragma pack(push, 1)

/** PKT_JOIN — Cliente se une al servidor. */
struct PacketJoin {
    PacketType type    = PacketType::JOIN;
    uint8_t    player_id;
    uint8_t    name_len;
    uint16_t   reserved;
    char       name[32];
};

/** PKT_JOIN_ACK — Servidor confirma la unión. */
struct PacketJoinAck {
    PacketType type       = PacketType::JOIN_ACK;
    uint8_t    player_id;
    uint8_t    player_count;
    uint8_t    reserved[2];
};

/**
 * PKT_PLAYER_STATE — Estado de posición/rotación/acción.
 *
 * Todos los vectores se envían como float IEEE-754 sin compresión.
 * Se usa en el bucle de estado (60 Hz objetivo).
 */
struct PacketPlayerState {
    PacketType type       = PacketType::PLAYER_STATE;
    uint8_t    player_id;
    /* Bits de Mario::MovementStates del emisor (antes reserved[3], mismo
     * tamaño en el wire): hipDrop/wallJump/squat. El receptor los escribe
     * en el puppet para que su controlMain no cancele las animaciones de
     * ground pound, wall jump y backflip (squat). */
    uint8_t    hip_drop;
    uint8_t    wall_jump;
    uint8_t    squat;

    // Posición (Vec3<f32>)
    float      pos_x;
    float      pos_y;
    float      pos_z;

    // Rotación (Vec3<f32>) — pitch, yaw, roll en radianes.
    float      rot_pitch;
    float      rot_yaw;
    float      rot_roll;

    // Acción del personaje (enum LUMAACTOR_STATE mapeado).
    int32_t    action;

    // Flags de estado (caminando, volando, etc.).
    int32_t    flags;

    // Velocidad del actor (LiveActor.mVelocity) — para que el actor remoto
    // se mueva/coja animaciones del propio motor sin depender solo del pos.
    float      vel_x;
    float      vel_y;
    float      vel_z;

    // Estado de animación derivado del local: 0=idle, 1=corriendo, 2=cae.
    int32_t    anim_state;

    /* ── Replicación directa de animación (estilo sm64coopdx) ──
     * Nombre BCK de la animación activa del local (XanimePlayer::
     * mCurrentBckName, p.ej. "基本"/"ジャンプ"/"落下"), en UTF-8.
     * El receptor la aplica al puppet vía changeAnimation. */
    char       anim_name[48];

    /* Pesos de pista del blend activo (XanimePlayer.mWeights[4]). */
    float      anim_weights[4];

    /* El local está en el suelo (bit onGround de Mario.mMovementStates).
     * El receptor lo sincroniza para que MarioAnimator::update() no
     * cancele "ジャンプ"/"落下" en el aire. */
    uint8_t    on_ground;

    /* ── Refinamiento visual (fase 2) ──────────────────────────
     * La serialización propaga sola vía sizeof; el receptor usa
     * group_name si viene no vacío, con anim_name (BCK) de respaldo. */

    /* Nombre del grupo de animación real (XanimeGroupInfo offset 0 →
     * mParent.mAnimationName, p.ej. "スピン"/"しゃがみ"). changeAnimation
     * lo trata como grupo primero (con fallback a BCK), así que replicar
     * salto/giro/agacharse no exige hardcodear nombres. */
    char       group_name[48];

    /* Rotación 3x3 (mMtx[0..2][0..2]) de MarioActor::mBaseMtx del
     * emisor. Durante acciones aéreas congeladas el receptor la copia
     * en mForcedBaseMtx del puppet y activa mBaseMtxForced, así
     * calcAndSetBaseMtx (MarioActor.cpp:2110) usa esa rotación como
     * base y extrae mHeadVec/mFrontVec de ella: la voltereta de 360°
     * del Backflip, el giro del Ground Pound y la inclinación del
     * Wall Jump se reproducen en el puppet. */
    float      basemtx_rot[9];

    /* Velocidad de animación del local (FrameCtrl.mRate, vía
     * XanimePlayer.mFrameCtrl). Sin esto el puppet va en cámara lenta:
     * MarioWalk::changeSpeed nunca corre del lado remoto. */
    float      anim_rate;

    /* Frame actual del FrameCtrl del emisor (mFrame = mRate + 4, f32).
     * El receptor lo escribe en el puppet al aplicar una animación
     * aérea para que la voltereta arranque en el frame exacto del
     * emisor (HipDropStart dura ~15 frames). */
    float      anim_frame;

    /* Mario.mTargetWalkSpeedIndex (u8): índice del que MarioAnimator::
     * update() deriva mWalkState. Se escribe sincronizado para que el
     * puppet corra a la velocidad correcta del local. */
    uint8_t    walk_speed_index;

    /* Mario.mFrontVec / Mario.mHeadVec: orientación 3D del local. El
     * receptor los copia para que el puppet mire/gle el mismo lado. */
    float      front_x;
    float      front_y;
    float      front_z;
    float      head_x;
    float      head_y;
    float      head_z;

    /* Mario.mJumpVec del local: velocidad de salto. El receptor lo
     * escribe en el puppet para que isRising() (mJumpVec·gravedad < 0)
     * sea verdadero y procJump (!isRising() → stopAnimation) no cancele
     * la animación aérea replicada. */
    float      jump_x;
    float      jump_y;
    float      jump_z;

    /* Bit jumping de Mario::MovementStates: se sincroniza para que el
     * receptor no cancele la animación de salto del puppet. */
    uint8_t    jumping;

    /* Evento "me saltaron encima": contador incremental (nunca pierde un
     * evento de 1 frame) + slot del puppet que recibió el pisotón. El que
     * fue pisado lo recibe y dispara el squash elástico en su actor local. */
    uint32_t   trample_seq;
    uint8_t    trample_target;
    uint8_t    reserved2[3];
};

/** PKT_KEEP_ALIVE — Ping simple para mantener peer vivo. */
struct PacketKeepAlive {
    PacketType type   = PacketType::KEEP_ALIVE;
    uint8_t    player_id;
    uint8_t    reserved[3];
};

/** PKT_DISCONNECT — Notificación de salida limpia. */
struct PacketDisconnect {
    PacketType type   = PacketType::DISCONNECT;
    uint8_t    player_id;
    uint8_t    reserved[3];
};

#pragma pack(pop)

// ── Constantes de protocolo ─────────────────────────────────────

static constexpr int PACKET_MAX_SIZE = 1500; // MTU estándar

/**
 * Obtener el tamaño en bytes de un paquete por su tipo.
 */
int protocol_packet_size(PacketType type);

/**
 * Validar que el encabezado del paquete coincide con los bytes recibidos.
 */
bool protocol_validate_header(const uint8_t* data, int length);

/**
 * Serializar un PacketPlayerState a un buffer de bytes.
 *
 * @return longitud escrita, o 0 si out_size es insuficiente.
 */
int protocol_serialize_player_state(const PacketPlayerState* pkt,
                                    uint8_t* out, int out_size);

/**
 * Deserializar un PacketPlayerState desde un buffer de bytes.
 *
 * @return puntero al struct deserializado (buffer interno estático), o nullptr.
 */
const PacketPlayerState* protocol_deserialize_player_state(
    const uint8_t* data, int length);

/**
 * Obtener el tipo de paquete desde el primer byte.
 */
PacketType protocol_parse_type(const uint8_t* data, int length);

} // namespace starlight::net
