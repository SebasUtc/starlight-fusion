/**
 * starlight_main.cpp — Punto de entrada del mod Starlight Fusion.
 *
 * Binario freestanding: cero CRT, cero linking a ws2_32/kernel32.
 * Se empaqueta como code/windows-x64/mod.dll dentro del .luma.
 *
 * Flujo:
 *   starlight_start()  → resuelve imports, registra time callback,
 *                        inicializa red y jugadores.
 *   Frame callback     → lee posición/rotación, envía/recibe red,
 *                        crea/elimina actores remotos, interpola.
 *   starlight_stop()   → elimina actores remotos, cancela callback,
 *                        cierra socket, cleanup.
 */

#include <luma.h>
#include <luma_net.h>
#include <luma_player.h>
#include <luma_time.h>
#include <luma_mods.h>

#include "net/starlight_net.hpp"
#include "net/starlight_protocol.hpp"
#include "net/starlight_player.hpp"

/* ── Tipos locales ─────────────────────────────────────────────── */

struct MarioActor;
struct Mario;
struct MarioAnimator;
struct XanimePlayer;
struct Vec3f { float x, y, z; };

/* ── Punteros a servicios resueltos por LumaCore ──────────────── */

static LumaNetLocalService* s_net_service = nullptr;
static LumaPlayerService* s_player_service = nullptr;
static LumaTimeService* s_time_service = nullptr;
static LumaModsService* s_mods_service = nullptr;

/* ── Puntero al módulo LumaCore (const LumaMod*) ──────────────── */

[[maybe_unused]] static const LumaCore* s_core = nullptr;
static const LumaMod* s_mod = nullptr;

/* ── Offsets de campos del actor (resueltos por LUMA_FIELD) ──── */

static int32_t g_off_pos = -1;  // offset de LiveActor.mPosition
static int32_t g_off_rot = -1;  // offset de LiveActor.mRotation
static int32_t g_off_vel = -1;  // offset de LiveActor.mVelocity (opcional)
static int32_t g_off_grav = -1; // offset de LiveActor.mGravity (opcional)

/* ── Offsets para animación del actor remoto (todos opcionales) ─ */

static int32_t g_off_mario = -1;        // offset de MarioActor.mMario
static int32_t g_off_mario_anim = -1;   // offset de MarioActor.mMarioAnim
static int32_t g_off_xanime = -1;       // offset de MarioAnimator.mXanimePlayer
static int32_t g_off_cur_anim = -1;     // offset de XanimePlayer.mCurrentAnimation
static int32_t g_off_stick = -1;        // offset de Mario.mStickPos
static int32_t g_off_weights = -1;      // offset de XanimePlayer.mWeights[4]
static int32_t g_off_movestates = -1;   // offset de Mario.mMovementStates
/* Posición en BITS del bitfield onGround dentro de Mario::MovementStates
 * (import de bitfield: el slot de LUMA_FIELD recibe la posición en bits,
 * no un offset en bytes; ver tests/mods/src/types/bits.c). */
static int32_t g_off_onground_bit = -1;

/* ── Offsets para el refinamiento visual (fase 2, todos opcionales) ─ */

static int32_t g_off_framectrl = -1;     // offset de XanimePlayer.mFrameCtrl
static int32_t g_off_rate = -1;          // offset de FrameCtrl.mRate
static int32_t g_off_walk_index = -1;    // offset de Mario.mTargetWalkSpeedIndex
static int32_t g_off_front_vec = -1;     // offset de Mario.mFrontVec
static int32_t g_off_head_vec = -1;      // offset de Mario.mHeadVec
/* Posición en BITS del bitfield jumping dentro de Mario::MovementStates
 * (mismo patrón que onGround; el slot recibe la posición en bits). */
static int32_t g_off_jumping_bit = -1;

/* Bits hipDrop/wallJump/squat de Mario::MovementStates (mismo patrón):
 * ground pound, wall jump y backflip los usan; el puppet los necesita para
 * que su controlMain no cancele esas animaciones. */
static int32_t g_off_hipdrop_bit = -1;
static int32_t g_off_walljump_bit = -1;
static int32_t g_off_squat_bit = -1;

/* MarioActor.mAnimationFrozen (bool): cuando es true, MarioModule::
 * changeAnimation/stopAnimation/changeAnimationNonStop son no-op (ver
 * MarioModule.cpp:96/107/119/128 y MarioAnimator::change:944). Se usa para
 * BLOQUEAR que la máquina de estados propia del puppet (procJump →
 * !isRising() → stopAnimation(nullptr), etc.) cancele la animación aérea
 * replicada y vuelva a "基本" antes de renderizar. XanimePlayer::update()
 * NO lo chequea, así que el FrameCtrl sigue avanzando con el freeze. */
static int32_t g_off_anim_frozen = -1;

/* Mario.mJumpVec (Vec3f dentro de Mario): velocidad de salto del local.
 * isRising() = mJumpVec·gravedad < 0 (MarioJump.cpp:26-35); procJump
 * cancela la animación aérea cuando !isRising() (MarioJump.cpp:1209-1212).
 * Sincronizarlo hacia el puppet mantiene isRising() verdadero y evita
 * que su propia máquina de estados revierta la animación a "基本". */
static int32_t g_off_jump_vec = -1;
/* MarioActor.mBaseMtx (Mtx34f, 3x4): matriz base final del actor
 * (escrita al final de calcAndSetBaseMtx, línea 2386). El emisor
 * lee su rotación 3x3; el receptor la escribe en mForcedBaseMtx del
 * puppet durante acciones aéreas congeladas. */
static int32_t g_off_base_mtx = -1;
/* MarioActor.mForcedBaseMtx (Mtx34f): la matriz que calcAndSetBaseMtx
 * usa como base cuando mBaseMtxForced == true (línea 2112) y de la
 * que extrae mHeadVec/mFrontVec (líneas 2116-2120). */
static int32_t g_off_forced_base_mtx = -1;
/* MarioActor.mBaseMtxForced (bool): activa la rama forced de
 * calcAndSetBaseMtx. El juego lo pone a false al final de cada
 * calcAndSetBaseMtx (línea 2395), así que el receptor lo reactiva
 * cada paquete mientras el puppet esté congelado en el aire. */
static int32_t g_off_base_mtx_forced = -1;

/* mCurrentBckName vive 16 bytes antes de mCurrentAnimation en XanimePlayer
 * (layout verificado: mFrameCtrlIndex/mNextFrameCtrlIndex terminan en 106,
 * padding a 112 → mCurrentBckName=112, mDefaultAnimation=120,
 * mCurrentAnimation=128). Con curanim=128 resuelto en runtime, bckName =
 * 112 sin import adicional. El viejo -8 leía mDefaultAnimation (basura). */
static constexpr int32_t OFF_BCK_NAME_FROM_CURANIM = -16;

/* mSimpleGroup vive 32 bytes después de mCurrentAnimation en XanimePlayer
 * (layout: mCurrentAnimation=128, mPendingAnimation=136, mCore=144,
 * mResourceTable=152, mSimpleGroup=160). Cuando mCurrentAnimation ==
 * mSimpleGroup la animación activa es una simple BCK (changeSimpleBck):
 * el nombre real vive en mCurrentBckName, no en el grupo. */
static constexpr int32_t OFF_SIMPLE_GROUP_FROM_CURANIM = 32;

/* ── Función del juego ───────────────────────────────────────── */

static const LumaFunction* s_get_player_actor_fn = nullptr;
static const LumaFunction* s_change_anim_fn = nullptr;

/* ── Estado del jugador local ────────────────────────────────── */

static bool s_local_actor_valid = false;

/* Puntero al actor local del frame anterior. Cuando cambia (menú→nivel,
 * transición de galaxia) los actores remotos quedaron en la escena
 * anterior y deben destruirse/recrearse. */
static MarioActor* s_prev_local_actor = nullptr;

/* ── Estado de actores remotos ───────────────────────────────── */

static LumaActor s_remote_actors[starlight::net::MAX_PLAYERS];

/* Último anim_state visto para cada actor remoto. En transiciones a/desde
 * el aire se invoca MarioActor::changeAnimation ("ジャンプ"/"落下"/"基本")
 * con validación estricta de punteros; correr/idle los gestiona el motor
 * vía mStickPos escrito cada frame. */
static int32_t s_remote_anim_state[starlight::net::MAX_PLAYERS] = { -1, -1, -1, -1 };

/* Último nombre BCK aplicado a cada actor remoto (la replicación directa
 * solo invoca changeAnimation cuando el nombre cambia). */
static char s_remote_anim_name[starlight::net::MAX_PLAYERS][48] = {};

/* onGround anterior de cada actor remoto: la transición 0→1 (aterrizaje)
 * fuerza "基本" en el puppet si sigue en una pose aérea/de aterrizaje y el
 * emisor ya está en "基本", para que mWeights[0..3] vuelvan a mover las
 * piernas de inmediato y no se quede deslizando en pose fija. */
static bool s_remote_was_airborne[starlight::net::MAX_PLAYERS] = { false, false, false, false };

/* Rotación 3x3 suavizada (9 floats) por slot para mForcedBaseMtx: se
 * lerp alfa=0.45 hacia la rotación del emisor a 60 Hz y se
 * re-ortonormaliza, evitando el salto de los paquetes a ~20 Hz. */
static float s_smooth_rot[starlight::net::MAX_PLAYERS][9] = {};

/* Log temporal de diagnóstico: último grupo/nombre enviado por el emisor.
 * Solo se loguea cuando CAMBIA, para ver la secuencia exacta de nombres
 * durante saltos y aterrizajes sin inundar el log (60 Hz). */
static char s_last_sent_anim[48] = {};

/* Log RX del receptor: último `want` aplicado a un puppet. Solo se loguea
 * cuando CAMBIA (rate-limited), para confirmar si el puppet mantuvo el
 * grupo o volvió a "基本" durante las 4 acciones aéreas. */
static char s_last_rx_anim[48] = {};

/* Freeze de animación del puppet (MarioActor.mAnimationFrozen): mientras
 * el emisor está en una de las 4 acciones aéreas, el puppet se congela
 * para que su propia máquina de estados NO pueda revertirlo a "基本"
 * (procJump → !isRising() → stopAnimation(nullptr) en MarioJump.cpp:
 * 1209-1212, updateGroundInfo al aterrizar, etc.). MarioModule::
 * changeAnimation/stopAnimation son no-op con el freeze (MarioModule.cpp:
 * 96/107/119/128) y MarioAnimator::change sale temprano (944), pero
 * XanimePlayer::update() NO lo chequea: el FrameCtrl sigue avanzando y
 * la animación se reproduce completa. */
static bool s_remote_anim_frozen[starlight::net::MAX_PLAYERS] = { false, false, false, false };

/* Contador de frames con el puppet congelado en una acción aérea. Al
 * llegar a 5 se loguea UNA vez el frame del FrameCtrl (mFrame = mRate +
 * 4, ambos f32) para confirmar que avanza (> 0.0f) y que el grupo se
 * mantiene durante varios frames. */
static int32_t s_remote_aerial_frames[starlight::net::MAX_PLAYERS] = { 0, 0, 0, 0 };

/* ── Estado de interpolación de tiempo ───────────────────────── */

static float s_dt = 1.0f / 60.0f;

/* Reloj monotónico acumulado en ms. OJO: now->frame_ns es el delta de la
 * frame anterior, NO un timestamp; acumularlo es lo único fiable para
 * rate-limits (usar el delta crudo hacía que elapsed nunca creciera). */
static uint64_t s_elapsed_ms = 0;

/* ── Helpers para acceder a campos del actor ─────────────────── */

static inline Vec3f* actor_get_pos(MarioActor* actor) {
    if (actor == nullptr || g_off_pos < 0) return nullptr;
    return reinterpret_cast<Vec3f*>(
        reinterpret_cast<uint8_t*>(actor) + static_cast<uint32_t>(g_off_pos));
}

static inline Vec3f* actor_get_rot(MarioActor* actor) {
    if (actor == nullptr || g_off_rot < 0) return nullptr;
    return reinterpret_cast<Vec3f*>(
        reinterpret_cast<uint8_t*>(actor) + static_cast<uint32_t>(g_off_rot));
}

static inline Vec3f* actor_get_vel(MarioActor* actor) {
    if (actor == nullptr || g_off_vel < 0) return nullptr;
    return reinterpret_cast<Vec3f*>(
        reinterpret_cast<uint8_t*>(actor) + static_cast<uint32_t>(g_off_vel));
}

static inline Vec3f* actor_get_grav(MarioActor* actor) {
    if (actor == nullptr || g_off_grav < 0) return nullptr;
    return reinterpret_cast<Vec3f*>(
        reinterpret_cast<uint8_t*>(actor) + static_cast<uint32_t>(g_off_grav));
}

/* Copiar un Vec3f de src a dst (cero memcpy). */
__attribute__((unused)) static void vec3_copy(Vec3f* dst, const Vec3f* src) {
    if (dst == nullptr || src == nullptr) return;
    dst->x = src->x;
    dst->y = src->y;
    dst->z = src->z;
}

/* ── Helpers de animación del actor remoto ───────────────────── */

/* Append un entero con signo a un buffer (formato decimal, sin stdlib).
 * `pos` es la posición inicial de escritura; devuelve la posición final. */
static int append_i32(char* buf, int len, int pos, int32_t v) {
    if (pos >= len) return pos;
    if (v < 0) {
        buf[pos++] = '-';
        v = -v;
        if (pos >= len) return pos;
    }
    if (v == 0) {
        buf[pos++] = '0';
        return pos;
    }
    char tmp[12];
    int n = 0;
    uint32_t uv = static_cast<uint32_t>(v);
    while (uv > 0 && n < 11) {
        tmp[n++] = static_cast<char>('0' + (uv % 10));
        uv /= 10;
    }
    if (n > len - pos) n = len - pos;
    for (int i = 0; i < n; ++i) {
        buf[pos + i] = tmp[n - 1 - i];
    }
    return pos + n;
}

/* Leer un puntero de miembro a `off` bytes de `base` (null si no resuelve). */
static inline void* field_ptr(const void* base, int32_t off) {
    if (base == nullptr || off < 0) return nullptr;
    return *reinterpret_cast<void* const*>(
        reinterpret_cast<const uint8_t*>(base) + static_cast<uint32_t>(off));
}

/* Validación estricta de la cadena de animación antes de invocar
 * MarioActor::changeAnimation: actor, mMario, mMarioAnim, mXanimePlayer y
 * mCurrentAnimation deben ser no-null (MarioAnimator::change derefrencia
 * mCurrentAnimation sin chequeo → crash 0xC0000005 si es null). */
static inline bool remote_anim_safe(MarioActor* actor) {
    if (actor == nullptr) return false;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return false;
    MarioAnimator* anim =
        static_cast<MarioAnimator*>(field_ptr(actor, g_off_mario_anim));
    if (anim == nullptr) return false;
    XanimePlayer* xanime =
        static_cast<XanimePlayer*>(field_ptr(anim, g_off_xanime));
    if (xanime == nullptr) return false;
    /* mCurrentAnimation solo se fija tras el primer changeAnimation exitoso;
     * si aún es null, el cambio derefrenciaría nullptr. */
    if (g_off_cur_anim >= 0 && field_ptr(xanime, g_off_cur_anim) == nullptr) {
        return false;
    }
    return true;
}

/* Invocar MarioActor::changeAnimation(name) con validación estricta.
 * name: puntero a cadena UTF-8 ("基本", "ジャンプ", "落下"). Devuelve true
 * solo si la invocación se ejecutó (función resuelta + actor seguro); el
 * receptor actualiza su caché de nombre SOLO con true, así un fallo
 * transitorio (puppet aún no inicializado) reintenta en el frame siguiente. */
static inline bool remote_change_anim(MarioActor* actor, const char* name) {
    if (s_change_anim_fn == nullptr || name == nullptr) return false;
    if (!remote_anim_safe(actor)) return false;
    void* args[3];
    args[0] = actor;
    args[1] = const_cast<char**>(&name);
    const char* second = nullptr;  // parámetro opcional (default nullptr)
    args[2] = const_cast<char**>(&second);
    s_change_anim_fn->invoke(args, nullptr);
    return true;
}

/* MarioActor.mAnimationFrozen: true → MarioModule::changeAnimation/
 * stopAnimation/changeAnimationNonStop son no-op y MarioAnimator::change
 * sale temprano; la máquina de estados propia del puppet no puede
 * cambiar/revertir la animación. XanimePlayer::update() no lo chequea,
 * así que el FrameCtrl sigue avanzando. */
static inline void actor_set_anim_frozen(MarioActor* actor, bool frozen) {
    if (actor == nullptr || g_off_anim_frozen < 0) return;
    /* mAnimationFrozen es un bool ESCALAR: la dirección es actor+off.
     * field_ptr() desreferencia (es para campos puntero), así que aquí se
     * usa la aritmética directa. */
    uint8_t* p = reinterpret_cast<uint8_t*>(actor) +
                 static_cast<uint32_t>(g_off_anim_frozen);
    *p = frozen ? 1 : 0;
}

/* Mario.mJumpVec: Vec3f ESCALAR dentro de Mario → dirección mario+off
 * (no field_ptr, que desreferencia). Ver g_off_jump_vec. */
static inline Vec3f* actor_jump_vec(MarioActor* actor) {
    if (actor == nullptr || g_off_mario < 0 || g_off_jump_vec < 0) return nullptr;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return nullptr;
    return reinterpret_cast<Vec3f*>(
        reinterpret_cast<uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_jump_vec));
}

/* ── Helpers de replicación directa de animación ──────────────── */

/* Puntero al XanimePlayer de la cadena de animación de un actor
 * (actor → mMarioAnim → mXanimePlayer), o nullptr si algún eslabón es null. */
static inline XanimePlayer* actor_xanime(MarioActor* actor) {
    if (actor == nullptr || g_off_mario_anim < 0 || g_off_xanime < 0) return nullptr;
    MarioAnimator* anim =
        static_cast<MarioAnimator*>(field_ptr(actor, g_off_mario_anim));
    if (anim == nullptr) return nullptr;
    return static_cast<XanimePlayer*>(field_ptr(anim, g_off_xanime));
}

/* Nombre BCK de la animación activa del actor (XanimePlayer::
 * mCurrentBckName, p.ej. "基本"/"ジャンプ"/"落下"), o nullptr. */
static inline const char* actor_current_bck_name(MarioActor* actor) {
    XanimePlayer* xanime = actor_xanime(actor);
    if (xanime == nullptr || g_off_cur_anim < 8) return nullptr;
    return *reinterpret_cast<const char* const*>(
        reinterpret_cast<const uint8_t*>(xanime) +
        static_cast<uint32_t>(g_off_cur_anim + OFF_BCK_NAME_FROM_CURANIM));
}

/* ¿La animación activa del actor es una SIMPLE (changeSimpleBck)? Se
 * detecta comparando mCurrentAnimation contra mSimpleGroup (offset 160 =
 * curanim + 32): en las simples el grupo no cambia entre animaciones y el
 * nombre real vive solo en mCurrentBckName. Si algún offset no resuelve,
 * asume "no simple" (comportamiento anterior: se replica por grupo). */
static inline bool actor_is_simple_anim(MarioActor* actor) {
    XanimePlayer* xanime = actor_xanime(actor);
    if (xanime == nullptr || g_off_cur_anim < 0) return false;
    const void* cur = field_ptr(xanime, g_off_cur_anim);
    if (cur == nullptr) return false;
    const void* simple = *reinterpret_cast<const void* const*>(
        reinterpret_cast<const uint8_t*>(xanime) +
        static_cast<uint32_t>(g_off_cur_anim + OFF_SIMPLE_GROUP_FROM_CURANIM));
    return cur == simple;
}

/* Puntero a XanimePlayer.mWeights[4] (4 floats), o nullptr si el offset
 * no resolvió (import opcional "f32": el type text de un array es el del
 * elemento; count vive en un atributo aparte de la fila de tipos). */
static inline float* actor_weights(XanimePlayer* xanime) {
    if (xanime == nullptr || g_off_weights < 0) return nullptr;
    return reinterpret_cast<float*>(
        reinterpret_cast<uint8_t*>(xanime) + static_cast<uint32_t>(g_off_weights));
}

/* Bit onGround de Mario.mMovementStates (bitfield importado; la posición
 * en bits la resuelve Luma). Devuelve true/false; si la cadena, el offset
 * o la posición no resuelven, `ok` sale en false (el llamante decide el
 * respaldo con velocity.y). */
static inline bool actor_on_ground_bit(MarioActor* actor, bool* ok) {
    *ok = false;
    if (actor == nullptr || g_off_mario < 0 || g_off_movestates < 0 ||
        g_off_onground_bit < 0) return false;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return false;
    const uint8_t* states = reinterpret_cast<const uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_movestates);
    *ok = true;
    return LUMA_BITS_GET(states, g_off_onground_bit, 1) != 0u;
}

/* Escribe el bit onGround de Mario.mMovementStates del actor remoto sin
 * tocar los demás bits (MarioAnimator::update() lee este bit y cancela
 * "ジャンプ"/"落下" si vale true estando el puppet en el aire). */
static inline void actor_set_on_ground_bit(MarioActor* actor, bool on) {
    if (actor == nullptr || g_off_mario < 0 || g_off_movestates < 0 ||
        g_off_onground_bit < 0) return;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return;
    uint8_t* states = reinterpret_cast<uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_movestates);
    LUMA_BITS_SET(states, g_off_onground_bit, 1, on ? 1u : 0u);
}

/* ── Helpers del refinamiento visual (fase 2) ────────────────── */

/* Nombre del grupo de animación activo: mCurrentAnimation apunta al
 * XanimeGroupInfo cuyo offset 0 es mParent.mAnimationName (p.ej.
 * "スピン"/"しゃがみ"). changeAnimation trata el nombre primero como
 * grupo (con fallback a BCK), así que replicar salto/giro/agacharse no
 * exige hardcodear nombres. */
static inline const char* actor_current_group_name(MarioActor* actor) {
    XanimePlayer* xanime = actor_xanime(actor);
    if (xanime == nullptr || g_off_cur_anim < 0) return nullptr;
    const void* group = field_ptr(xanime, g_off_cur_anim);
    if (group == nullptr) return nullptr;
    return *reinterpret_cast<const char* const*>(group);  // offset 0
}

/* Rate de la animación activa (FrameCtrl.mRate vía XanimePlayer.
 * mFrameCtrl). El puppet nunca pasa por MarioWalk::changeSpeed, así que
 * sin este valor iría en cámara lenta. Devuelve 1.0 si algo no resuelve. */
static inline float actor_anim_rate(MarioActor* actor) {
    XanimePlayer* xanime = actor_xanime(actor);
    if (xanime == nullptr || g_off_framectrl < 0 || g_off_rate < 0) return 1.0f;
    const void* fc = field_ptr(xanime, g_off_framectrl);
    if (fc == nullptr) return 1.0f;
    return *reinterpret_cast<const float*>(
        reinterpret_cast<const uint8_t*>(fc) +
        static_cast<uint32_t>(g_off_rate));
}

/* Puntero a Mario.mTargetWalkSpeedIndex (u8) del actor, o nullptr. */
static inline uint8_t* actor_walk_index(MarioActor* actor) {
    if (actor == nullptr || g_off_mario < 0 || g_off_walk_index < 0) return nullptr;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return nullptr;
    return reinterpret_cast<uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_walk_index);
}

/* Puntero a Mario.mFrontVec del actor, o nullptr (orientación 3D). */
static inline Vec3f* actor_front_vec(MarioActor* actor) {
    if (actor == nullptr || g_off_mario < 0 || g_off_front_vec < 0) return nullptr;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return nullptr;
    return reinterpret_cast<Vec3f*>(
        reinterpret_cast<uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_front_vec));
}

/* Puntero a Mario.mHeadVec del actor, o nullptr. */
static inline Vec3f* actor_head_vec(MarioActor* actor) {
    if (actor == nullptr || g_off_mario < 0 || g_off_head_vec < 0) return nullptr;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return nullptr;
    return reinterpret_cast<Vec3f*>(
        reinterpret_cast<uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_head_vec));
}

/* Bit jumping de Mario.mMovementStates (mismo patrón que onGround). */
static inline bool actor_jumping_bit(MarioActor* actor, bool* ok) {
    *ok = false;
    if (actor == nullptr || g_off_mario < 0 || g_off_movestates < 0 ||
        g_off_jumping_bit < 0) return false;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return false;
    const uint8_t* states = reinterpret_cast<const uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_movestates);
    *ok = true;
    return LUMA_BITS_GET(states, g_off_jumping_bit, 1) != 0u;
}

/* Escribe el bit jumping de Mario.mMovementStates del actor remoto sin
 * tocar los demás bits (mismo motivo que onGround: el motor puede cancelar
 * la animación aérea del puppet si el bit contradice su estado interno). */
static inline void actor_set_jumping_bit(MarioActor* actor, bool on) {
    if (actor == nullptr || g_off_mario < 0 || g_off_movestates < 0 ||
        g_off_jumping_bit < 0) return;
    Mario* mario = static_cast<Mario*>(field_ptr(actor, g_off_mario));
    if (mario == nullptr) return;
    uint8_t* states = reinterpret_cast<uint8_t*>(mario) +
        static_cast<uint32_t>(g_off_movestates);
    LUMA_BITS_SET(states, g_off_jumping_bit, 1, on ? 1u : 0u);
}



/* Copia hasta 47 bytes de src a dst (cero strcpy). Buffers de nombre
 * de animación de 48 bytes (47 chars + \0): las cadenas del juego son
 * UTF-8 y しゃがみジャンプ/スピンヒップドロップ開始/着地 miden 16-39
 * bytes, así que 32 no bastaba (se truncaba el último carácter). */
static inline void sf_strncpy24(char* dst, const char* src) {
    int i = 0;
    for (; i < 47 && src[i] != '\0'; ++i) dst[i] = src[i];
    dst[i] = '\0';
}

/* ¿Iguales los dos nombres BCK (cero strcmp)? Compara hasta 48 bytes. */
static inline bool sf_str_equal24(const char* a, const char* b) {
    int i = 0;
    for (; i < 48; ++i) {
        if (a[i] != b[i]) return false;
        if (a[i] == '\0') return true;
    }
    return true;
}

/* ¿El nombre de grupo es una animación aérea o de aterrizaje? La lista
 * proviene de los nombres reales volcados en host.log/client.log (grp=).
 * Se usa para decidir cuándo reafirmar el pose del emisor y cuándo forzar
 * "基本" al aterrizar. */
static inline bool is_air_or_landing_anim(const char* name) {
    if (name == nullptr || name[0] == '\0') return false;
    static const char* const kAirAnims[] = {
        "ジャンプ", "ジャンプB", "ジャンプC",  /* saltos normal/largo/lado */
        "しゃがみジャンプ",                  /* backflip */
        "落下",                             /* caída libre */
        "空中ひねり",                       /* giro en el aire */
        "着地", "着地B", "着地C",           /* aterrizajes */
        "着地ターン", "着地幅とび", "すべり着地",
        "ハード着地", "逆着地", "ショート着地",
    };
    for (size_t i = 0; i < sizeof(kAirAnims) / sizeof(kAirAnims[0]); ++i) {
        if (sf_str_equal24(name, kAirAnims[i])) return true;
    }
    return false;
}

/* ¿Es una de las 4 acciones aéreas problemáticas (wall jump, backflip,
 * 2.º salto del triple jump y ground pound)? Se compara contra el nombre
 * de GRUPO (壁ジャンプ/しゃがみジャンプ/ジャンプB/ヒップドロップ*) y contra
 * el BCK real (WallJump/JumpBack/Jump2/HipDrop*). Sirve para forzar
 * on_ground=0 en el puppet antes de re-aplicar la animación: así
 * MarioAnimator::update() (línea 296, isAnimationRunSimple + onGround →
 * stopAnimation) no la cancela por creer que el puppet sigue en el suelo
 * (desfase del paquete a 20 Hz vs motor a 60 Hz). */
static inline bool is_aerial_action_anim(const char* name) {
    if (name == nullptr || name[0] == '\0') return false;
    static const char* const kAerial[] = {
        /* Grupos reales (singleAnimeTable de MarioAnimatorData.cpp) */
        "壁ジャンプ",       /* wall jump  → WallJump */
        "しゃがみジャンプ", /* backflip   → JumpBack */
        "ジャンプB",        /* triple 2.º → Jump2 */
        "ヒップドロップ開始", /* ground pound → HipDropStart */
        "ヒップドロップ",    /* → HipDrop */
        "ヒップドロップ着地", /* → HipDropLand */
        "スピンヒップドロップ開始", /* spin ground pound */
        "スピンヒップドロップ",
        "スピンヒップドロップ着地",
        /* BCK de respaldo (cuando group_name viene vacío) */
        "WallJump", "JumpBack", "Jump2",
        "HipDropStart", "HipDrop", "HipDropLand",
        /* Spin Ground Pound (Giro Estrella + Z): BCK ASCII reales del log. */
        "HipDropHomingStart", "HipDropHoming", "HipDropHomingLand",
    };
    for (size_t i = 0; i < sizeof(kAerial) / sizeof(kAerial[0]); ++i) {
        if (sf_str_equal24(name, kAerial[i])) return true;
    }
    return false;
}

/* Raíz cuadrada segura para la re-ortonormalización de ejes.
 * Freestanding (sin <cmath>): estimación por bits del exponente +
 * 6 iteraciones de Newton (precisión sobrada para normalizar). */
static inline float sf_sqrt(float v) {
    if (v <= 0.0f) return 0.0f;
    union { float f; int32_t i; } u;
    u.f = v;
    u.i = (u.i >> 1) + 0x1fc00000;
    float g = u.f;
    for (int i = 0; i < 6; ++i) g = 0.5f * (g + v / g);
    return g;
}

/* ── Callback de tiempo (LumaTimeService::on_frame) ──────────── */

static void starlight_frame_callback(void* user, const LumaTimeNow* now) {
    (void)user;
    const LumaCore* core = s_core;
    if (core == nullptr) return;

    /* ── Tiempo ──────────────────────────────────────────── */
    uint64_t now_ms = 0;
    if (now != nullptr) {
        s_dt = static_cast<float>(now->frame_ns) / 1000000000.0f;
        /* now->frame_ns = delta de la frame anterior en ns → acumular. */
        s_elapsed_ms += static_cast<uint64_t>(now->frame_ns / 1000000ULL);
        now_ms = s_elapsed_ms;
    } else {
        s_dt = 1.0f / 60.0f;
        /* Fallback a monotonic_ns si now es nullptr. */
        if (s_time_service != nullptr) {
            now_ms = static_cast<uint64_t>(
                s_time_service->monotonic_ns(nullptr) / 1000000ULL);
        }
    }

    /* ── Paso 2: obtener actor local ─────────────────────── */
    MarioActor* local_actor = nullptr;
    if (s_get_player_actor_fn != nullptr) {
        s_get_player_actor_fn->invoke(nullptr, &local_actor);
    }

    /* ── Paso 2b: ciclo de escena ────────────────────────── */
    /* Si el puntero del actor local cambió (menú→nivel, transición de
     * galaxia, muerte), los actores remotos pertenecen a la escena
     * anterior. Nebula YA los destruyó con la escena: NO llamar a
     * s_player_service->remove() con handles viejos (produces
     * "player.remove ... not its own" y puede fallar sobre memoria
     * liberada). Solo limpiar los handles y forzar recreación con make()
     * en la nueva escena. */
    if (local_actor != s_prev_local_actor) {
        for (int slot = 1; slot < starlight::net::MAX_PLAYERS; ++slot) {
            s_remote_actors[slot] = nullptr;
            s_remote_anim_state[slot] = -1;
            s_remote_anim_name[slot][0] = '\0';
            s_remote_was_airborne[slot] = false;
            s_remote_anim_frozen[slot] = false;
            s_remote_aerial_frames[slot] = 0;
        }
        s_last_rx_anim[0] = '\0';
        /* Resetear world_synced: el próximo PLAYER_STATE hará snap y
         * make() recreará los actores en la escena activa. */
        starlight::net::player_reset_world_sync();
        s_prev_local_actor = local_actor;
    }

    if (local_actor != nullptr && g_off_pos >= 0 && g_off_rot >= 0) {
        Vec3f* pos = actor_get_pos(local_actor);
        Vec3f* rot = actor_get_rot(local_actor);

        if (pos != nullptr && rot != nullptr) {
            starlight::net::Vec3f player_pos{pos->x, pos->y, pos->z};
            starlight::net::Vec3f player_rot{rot->x, rot->y, rot->z};
            starlight::net::player_set_local_state(player_pos, player_rot);
            s_local_actor_valid = true;
        }

        /* Velocidad local → paquete (mVelocity del actor real). */
        Vec3f* lvel = actor_get_vel(local_actor);
        if (lvel != nullptr) {
            starlight::net::Vec3f nvel{lvel->x, lvel->y, lvel->z};
            starlight::net::player_set_local_velocity(nvel);

            /* Derivar anim_state: 2=cae (vel.y muy negativa),
             * 1=corriendo (rápido en el plano XZ), 0=idle. */
            float hs_sq = lvel->x * lvel->x + lvel->z * lvel->z;
            int32_t anim = 0;
            if (lvel->y < -20.0f) {
                anim = 2;
            } else if (hs_sq > 400.0f) { /* > 20 u/s */
                anim = 1;
            }
            starlight::net::player_set_local_anim(anim);
        }

        /* ── Replicación directa de animación: lectura del local ──
         * Nombre BCK real de la animación activa (XanimePlayer::
         * mCurrentBckName), nombre del GRUPO (mParent.mAnimationName del
         * XanimeGroupInfo activo), los 4 pesos de pista, el rate del
         * FrameCtrl, el walk speed index, los bits onGround/jumping de
         * mMovementStates y la orientación (mFrontVec/mHeadVec). Se
         * empaquetan tal cual (estilo packet_player.c de sm64coopdx) y el
         * receptor los aplica directo al puppet. */
        const char* bck = actor_current_bck_name(local_actor);
        if (bck != nullptr) {
            starlight::net::LocalAnimData data{};
            sf_strncpy24(data.anim_name, bck);

            /* Animaciones SIMPLES (changeSimpleBck: 2.º/3.er salto de triple
             * jump, wall jump, backflip, ground pound...): mCurrentAnimation
             * sigue apuntando al grupo simple genérico y el nombre real vive
             * solo en mCurrentBckName. Se deja group_name vacío para que el
             * receptor use anim_name (BCK) como objetivo del changeAnimation.
             * Las no simples (スピン, しゃがみ, 基本...) conservan su grupo. */
            if (!actor_is_simple_anim(local_actor)) {
                const char* grp = actor_current_group_name(local_actor);
                if (grp != nullptr) {
                    sf_strncpy24(data.group_name, grp);
                }
            }

            float* lw = actor_weights(actor_xanime(local_actor));
            if (lw != nullptr) {
                data.anim_weights[0] = lw[0];
                data.anim_weights[1] = lw[1];
                data.anim_weights[2] = lw[2];
                data.anim_weights[3] = lw[3];
            }

            data.anim_rate = actor_anim_rate(local_actor);

            /* Frame actual del FrameCtrl (mFrame = mRate + 4): el
             * receptor lo escribe al aplicar animaciones aéreas para
             * arrancar la voltereta en el frame exacto del emisor. */
            XanimePlayer* lx = actor_xanime(local_actor);
            if (lx != nullptr && g_off_framectrl >= 0 && g_off_rate >= 0) {
                void* lrc = field_ptr(lx, g_off_framectrl);
                if (lrc != nullptr) {
                    data.anim_frame = *reinterpret_cast<float*>(
                        reinterpret_cast<uint8_t*>(lrc) +
                        static_cast<uint32_t>(g_off_rate) + 4u);
                }
            }

            uint8_t* lwi = actor_walk_index(local_actor);
            if (lwi != nullptr) {
                data.walk_speed_index = *lwi;
            }

            /* onGround: bit exacto de mMovementStates; si el offset no
             * resolvió, respaldo con velocity.y (~en el suelo si no cae). */
            bool ok = false;
            bool on_ground = actor_on_ground_bit(local_actor, &ok);
            if (!ok && lvel != nullptr) {
                on_ground = lvel->y > -1.0f;
            }
            data.on_ground = on_ground ? 1 : 0;

            /* jumping: mismo bit exacto; sin respaldo (queda 0 si no
             * resolvió, el receptor igual sincroniza onGround). */
            bool jok = false;
            data.jumping = actor_jumping_bit(local_actor, &jok) ? 1 : 0;

            /* hipDrop/wallJump/squat: NO se sincronizan al puppet. El
             * puppet con INPUT_NONE ejecuta procHipDrop()/chequeos de pared
             * con punteros sin inicializar (mHipDropStartAnim == nullptr) y
             * llama stopAnimation(nullptr) cancelando la animación; squat=1
             * activa la rama de agachado de MarioAnimator::update() pisando
             * しゃがみジャンプ (backflip). Solo se sincronizan onGround y
             * jumping. */
            data.hip_drop = 0;
            data.wall_jump = 0;
            data.squat = 0;

            Vec3f* lfv = actor_front_vec(local_actor);
            if (lfv != nullptr) {
                data.front_vec.x = lfv->x;
                data.front_vec.y = lfv->y;
                data.front_vec.z = lfv->z;
            }
            Vec3f* lhv = actor_head_vec(local_actor);
            if (lhv != nullptr) {
                data.head_vec.x = lhv->x;
                data.head_vec.y = lhv->y;
                data.head_vec.z = lhv->z;
            }

            /* mJumpVec: mantiene isRising() verdadero en el puppet para
             * que procJump no cancele la animación aérea. */
            Vec3f* ljv = actor_jump_vec(local_actor);
            if (ljv != nullptr) {
                data.jump_vec.x = ljv->x;
                data.jump_vec.y = ljv->y;
                data.jump_vec.z = ljv->z;
            }

            /* Rotación 3x3 de MarioActor::mBaseMtx (la matriz base
             * final del frame anterior): el receptor la copia en
             * mForcedBaseMtx del puppet y activa mBaseMtxForced
             * durante acciones aéreas congeladas, así la voltereta/
             * giro/inclinación del emisor se replica en el puppet. */
            if (g_off_base_mtx >= 0 && local_actor != nullptr) {
                const float* bm = reinterpret_cast<const float*>(
                    reinterpret_cast<const uint8_t*>(local_actor) +
                    static_cast<uint32_t>(g_off_base_mtx));
                data.basemtx_rot[0] = bm[0];
                data.basemtx_rot[1] = bm[1];
                data.basemtx_rot[2] = bm[2];
                data.basemtx_rot[3] = bm[4];
                data.basemtx_rot[4] = bm[5];
                data.basemtx_rot[5] = bm[6];
                data.basemtx_rot[6] = bm[8];
                data.basemtx_rot[7] = bm[9];
                data.basemtx_rot[8] = bm[10];
            }

            /* ── Log temporal compacto: solo cuando cambia el nombre ──
             * Permite ver la secuencia exacta de grupos/BCK durante
             * saltos y aterrizajes (ジャンプ→落下→着地→基本, 幅とび,
             * しゃがみジャンプ...) sin inundar el log a 60 Hz. */
            const char* sent = data.group_name[0] != '\0'
                                   ? data.group_name
                                   : data.anim_name;
            if (sent[0] != '\0' && !sf_str_equal24(sent, s_last_sent_anim)) {
                sf_strncpy24(s_last_sent_anim, sent);
                /* Cambio de BCK: enviar YA (no esperar el tick de 40 ms)
                 * para no perder el arranque de acciones cortas como
                 * HipDropStart (~15 frames). */
                starlight::net::starlight_net_mark_anim_dirty();
                if (core->log != nullptr) {
                    char msg[128];
                    int p = 0;
                    const char* pre = "[starlight] grp=";
                    while (*pre != '\0' && p < 127) { msg[p++] = *pre++; }
                    const char* nm = sent;
                    while (*nm != '\0' && p < 90) { msg[p++] = *nm++; }
                    const char* mid = " bck=";
                    while (*mid != '\0' && p < 127) { msg[p++] = *mid++; }
                    const char* bk = data.anim_name;
                    while (*bk != '\0' && p < 115) { msg[p++] = *bk++; }
                    msg[p++] = ' ';
                    msg[p++] = 'o'; msg[p++] = 'g'; msg[p++] = '=';
                    msg[p++] = data.on_ground ? '1' : '0';
                    msg[p++] = ' ';
                    msg[p++] = 'j'; msg[p++] = 'm'; msg[p++] = 'p'; msg[p++] = '=';
                    msg[p++] = data.jumping ? '1' : '0';
                    msg[p] = '\0';
                    core->log(s_mod, msg);
                }
            }

            starlight::net::player_set_local_anim_data(data);
        }
    }

    /* ── Paso 3: frame de red (SIEMPRE, no depende del actor) ── */
    starlight::net::starlight_net_frame(s_mod, s_net_service,
                                        now_ms, s_dt);

    /* ── Paso 3b: interpolación (solo si actor válido) ────── */
    if (s_local_actor_valid) {
        starlight::net::player_update_interpolation(s_dt);
    }

    /* ── Paso 4: sincronizar actores remotos ─────────────── */
    /* Solo si el módulo holds el servicio "player". */
    if (core->holds("player") == 1) {
        for (int slot = 1; slot < starlight::net::MAX_PLAYERS; ++slot) {
            starlight::net::PlayerData* pdata =
                starlight::net::player_get(static_cast<uint8_t>(slot));
            if (pdata == nullptr) continue;

            if (pdata->active && pdata->world_synced) {
                /* Jugador activo y ya recibió PLAYER_STATE con posición —
                   solo entonces crear el actor remoto. Esto evita que los
                   jugadores aparezcan en el menú de selección de mundos. */
                /* Omitir el jugador local: su actor ya existe (localMario).
                   Solo crear actores para jugadores remotos. */
                if (pdata->id == starlight::net::player_get_local_id())
                    continue;

                /* Jugador activo — crear actor remoto si no existe. */
                if (s_remote_actors[slot] == nullptr) {
                    LumaPlayerInit init{};
                    init.size = sizeof(LumaPlayerInit);
                    init.input = LUMA_PLAYER_INPUT_NONE;
                    init.pad = 0;
                    init.pos[0] = pdata->current_pos.x;
                    init.pos[1] = pdata->current_pos.y;
                    init.pos[2] = pdata->current_pos.z;
                    init.rot[0] = pdata->current_rot.x;
                    init.rot[1] = pdata->current_rot.y;
                    init.rot[2] = pdata->current_rot.z;

                    if (s_player_service != nullptr && s_mod != nullptr) {
                        s_player_service->make(s_mod, &init, &s_remote_actors[slot]);

                        /* ── Diagnóstico: player make ──────────────── */
                        if (s_core != nullptr && s_core->log != nullptr) {
                            char msg[160]; int p = 0;
                            char* end = msg + sizeof(msg) - 1;
                            /* helper inline: entero con signo */
                            auto app_i32 = [&msg, &p, end](int32_t v) {
                                char tmp[14]; int t = 0;
                                uint32_t u;
                                if (v < 0) { msg[p++] = '-'; u = static_cast<uint32_t>(-(int64_t)v); }
                                else { u = static_cast<uint32_t>(v); }
                                if (u == 0) { tmp[t++] = '0'; }
                                while (u > 0 && t < 12) { tmp[t++] = (char)('0' + (u % 10)); u /= 10; }
                                while (t > 0 && p < static_cast<int>(end - msg)) { msg[p++] = tmp[--t]; }
                            };
                            const char* s0 = "[starlight] player_make slot=";
                            while (*s0 != '\0' && p < 140) { msg[p++] = *s0++; }
                            app_i32(slot);
                            const char* s1 = " g_off_pos=";
                            while (*s1 != '\0' && p < 140) { msg[p++] = *s1++; }
                            app_i32(g_off_pos);
                            msg[p++] = ' ';
                            uintptr_t addr = reinterpret_cast<uintptr_t>(s_remote_actors[slot]);
                            const char* ok = s_remote_actors[slot] == nullptr ? "null" : "ok";
                            const char* s2 = "ptr=";
                            while (*s2 != '\0' && p < 140) { msg[p++] = *s2++; }
                            if (addr == 0) { msg[p++] = '0'; }
                            else {
                                char tmp[16]; int t = 0;
                                while (addr > 0 && t < 15) {
                                    int d = addr % 16; addr /= 16;
                                    tmp[t++] = (char)(d < 10 ? '0' + d : 'a' + (d - 10));
                                }
                                while (t > 0 && p < 140) { msg[p++] = tmp[--t]; }
                            }
                            msg[p++] = ' ';
                            while (*ok != '\0' && p < 140) { msg[p++] = *ok++; }
                            const char* s3 = " xyz=";
                            while (*s3 != '\0' && p < 140) { msg[p++] = *s3++; }
                            app_i32(static_cast<int32_t>(pdata->current_pos.x));
                            msg[p++] = ',';
                            app_i32(static_cast<int32_t>(pdata->current_pos.y));
                            msg[p++] = ',';
                            app_i32(static_cast<int32_t>(pdata->current_pos.z));
                            msg[p] = '\0';
                            s_core->log(s_mod, msg);
                        }
                    }
                    /* Solo escribir si make() realmente creó el actor (no null).
                     * Evita crash por puntero nulo al desreferenciar offsets. */
                    if (s_remote_actors[slot] != nullptr) {
                        uint8_t* mem =
                            reinterpret_cast<uint8_t*>(s_remote_actors[slot]);
                        if (g_off_pos >= 0) {
                            Vec3f* out =
                                reinterpret_cast<Vec3f*>(mem + static_cast<uint32_t>(g_off_pos));
                            out->x = pdata->current_pos.x;
                            out->y = pdata->current_pos.y;
                            out->z = pdata->current_pos.z;
                        }
                        if (g_off_rot >= 0) {
                            Vec3f* out =
                                reinterpret_cast<Vec3f*>(mem + static_cast<uint32_t>(g_off_rot));
                            out->x = pdata->current_rot.x;
                            out->y = pdata->current_rot.y;
                            out->z = pdata->current_rot.z;
                        }
                        if (g_off_vel >= 0) {
                            Vec3f* out =
                                reinterpret_cast<Vec3f*>(mem + static_cast<uint32_t>(g_off_vel));
                            out->x = pdata->velocity.x;
                            out->y = pdata->velocity.y;
                            out->z = pdata->velocity.z;
                        }
                        Vec3f* grav = actor_get_grav(
                            reinterpret_cast<MarioActor*>(s_remote_actors[slot]));
                        if (grav != nullptr) {
                            grav->x = 0; grav->y = 0; grav->z = 0;
                        }
                        /* El actor nace en el estado actual del remoto: no
                         * disparar changeAnimation redundante el primer frame. */
                        s_remote_anim_state[slot] = pdata->anim_state;
                        /* Forzar la primera aplicación del BCK real: el
                         * puppet nace con su animación default, no con la
                         * del emisor. */
                        s_remote_anim_name[slot][0] = '\0';
                        /* Nace en el aire si el remoto viene cayendo; si
                         * nace en el suelo, no disparar el aterrizaje
                         * limpio (ya está en "基本" de fábrica). */
                        s_remote_was_airborne[slot] = pdata->on_ground == 0;
                    }
                } else {
                    /* Actor ya existe — actualizar posición/rotación/velocidad
                     * TODOS los frames (antes solo se escribía al recibir
                     * paquetes y la rotación se congelaba entre ellos). */
                    uint8_t* mem =
                        reinterpret_cast<uint8_t*>(s_remote_actors[slot]);
                    if (g_off_pos >= 0) {
                        Vec3f* out =
                            reinterpret_cast<Vec3f*>(mem + static_cast<uint32_t>(g_off_pos));
                        out->x = pdata->current_pos.x;
                        out->y = pdata->current_pos.y;
                        out->z = pdata->current_pos.z;
                    }
                    if (g_off_rot >= 0) {
                        Vec3f* out =
                            reinterpret_cast<Vec3f*>(mem + static_cast<uint32_t>(g_off_rot));
                        out->x = pdata->current_rot.x;
                        out->y = pdata->current_rot.y;
                        out->z = pdata->current_rot.z;
                    }
                    /* Velocidad sincronizada: el motor usa mVelocity para las
                     * animaciones de correr/dash; si el actor remoto no la
                     * tiene, se queda en idle aunque se mueva. */
                    if (g_off_vel >= 0) {
                        Vec3f* out =
                            reinterpret_cast<Vec3f*>(mem + static_cast<uint32_t>(g_off_vel));
                        out->x = pdata->velocity.x;
                        out->y = pdata->velocity.y;
                        out->z = pdata->velocity.z;
                    }
                    /* Gravedad a cero: la posición ya viene interpolada del
                     * paquete; si el actor aplicara gravedad propia caería
                     * doble (o se hundiría en el suelo). */
                    Vec3f* grav = actor_get_grav(
                        reinterpret_cast<MarioActor*>(s_remote_actors[slot]));
                    if (grav != nullptr) {
                        grav->x = 0; grav->y = 0; grav->z = 0;
                    }

                    /* ── Replicación directa de animación ─────────────
                     * (estilo packet_player.c de sm64coopdx). El puppet
                     * se crea con input NONE: su inputStick() pisa
                     * mStickPos a 0 cada frame y su máquina de estados
                     * cancela "ジャンプ"/"落下" al instante. Por eso se
                     * ignora el stick y se replica la animación REAL del
                     * emisor: changeAnimation solo al cambiar el nombre
                     * (grupo preferido, BCK de respaldo), y cada frame
                     * pesos, rate, walk index, orientación y bits. */
                    MarioActor* ractor =
                        reinterpret_cast<MarioActor*>(s_remote_actors[slot]);

                    /* onGround: sincroniza el bit de mMovementStates para
                     * que MarioAnimator::update() no cancele la animación
                     * aérea del puppet. Se fuerza a 0 mientras pdata->jumping
                     * o la animación activa sea una de las 4 acciones aéreas
                     * (wall jump / backflip / 2.º triple / ground pound,
                     * detectadas por su BCK ASCII) — así la línea 296 de
                     * MarioAnimator::update() no dispara stopAnimation(nullptr). */
                    bool r_on_ground = pdata->on_ground != 0;
                    if (pdata->jumping || is_aerial_action_anim(pdata->anim_name)) {
                        r_on_ground = false;
                    }
                    actor_set_on_ground_bit(ractor, r_on_ground);

                    /* ── Aterrizaje (transición aire→suelo, sin skate) ───
                     * Si el puppet sigue en una pose aérea/de aterrizaje y
                     * el emisor ya volvió a "基本", se fuerza "基本" para que
                     * mWeights[0..3] muevan las piernas de inmediato (si no,
                     * desliza en pose fija). Se resetea además el nombre
                     * cacheado para que el bloque de abajo reaplique YA el
                     * grupo+pesos reales del emisor este frame. */
                    if (s_remote_was_airborne[slot] && r_on_ground) {
                        const char* cur_grp = actor_current_group_name(ractor);
                        if (is_air_or_landing_anim(cur_grp)) {
                            const bool remote_on_bas =
                                pdata->group_name[0] == '\0' ||
                                sf_str_equal24(pdata->group_name, "基本");
                            /* HipDropLand: el emisor sigue en la pose de
                             * aterrizaje del ground pound; no sobrescribir
                             * con "基本" hasta que vuelva a 基本/WalkSoft/
                             * Run (cuando anim_name ya no es HipDropLand). */
                            const bool in_hip_land =
                                sf_str_equal24(pdata->anim_name, "HipDropLand") ||
                                sf_str_equal24(pdata->anim_name, "HipDropHomingLand");
                            if (remote_on_bas && !in_hip_land) {
                                /* Descongelar antes de forzar "基本": con
                                 * mAnimationFrozen activo, changeAnimation
                                 * sería no-op y el puppet se quedaría en la
                                 * pose aérea congelada tras aterrizar. */
                                actor_set_anim_frozen(ractor, false);
                                s_remote_anim_frozen[slot] = false;
                                s_remote_aerial_frames[slot] = 0;
                                remote_change_anim(ractor, "基本");
                            }
                        }
                        s_remote_anim_name[slot][0] = '\0';
                    }
                    s_remote_was_airborne[slot] = !r_on_ground;

                    /* jumping: mismo motivo que onGround — el motor puede
                     * cancelar la animación aérea del puppet si el bit
                     * contradice su estado interno. */
                    actor_set_jumping_bit(ractor, pdata->jumping != 0);

                    /* hipDrop/wallJump/squat: NO se aplican al puppet. Con
                     * estos bits activados el Mario::update() propio del
                     * puppet ejecuta procHipDrop()/chequeos de pared con
                     * punteros sin inicializar (mHipDropStartAnim == nullptr)
                     * y llama stopAnimation(nullptr) cancelando la animación;
                     * squat=1 activa la rama de agachado de
                     * MarioAnimator::update() pisando しゃがみジャンプ
                     * (backflip). Solo se sincronizan onGround y jumping. */

                    /* want/bm_freeze hoisted: la condición de congelado en
                     * el aire se decide UNA vez por frame y se reutiliza en
                     * el fallback de pesos y en la réplica de mForcedBaseMtx
                     * (misma condición que el freeze aéreo). */
                    const char* want =
                        pdata->group_name[0] != '\0'
                            ? pdata->group_name
                            : pdata->anim_name;
                    const bool bm_in_air = !r_on_ground || pdata->jumping;
                    const bool bm_ground_grp =
                        sf_str_equal24(want, "基本") ||
                        sf_str_equal24(want, "しゃがみ基本");
                    const bool bm_freeze =
                        bm_in_air && !bm_ground_grp &&
                        !sf_str_equal24(pdata->anim_name, "SquatWait") &&
                        g_off_anim_frozen >= 0;

                    /* Pesos de blend cada frame (si el offset resolvió). */
                    XanimePlayer* rx = actor_xanime(ractor);
                    float* rw = actor_weights(rx);
                    if (rw != nullptr) {
                        rw[0] = pdata->anim_weights[0];
                        rw[1] = pdata->anim_weights[1];
                        rw[2] = pdata->anim_weights[2];
                        rw[3] = pdata->anim_weights[3];
                        /* Peso de pista 0: si esta frame congela en el aire
                         * (bm_freeze) y el paquete trae peso 0 en la pista 0
                         * (viene de SquatWait, del Giro Estrella o de una
                         * transición rápida), se fuerza rw[0]=1.0 y se
                         * limpian las demás pistas. Generalizado a TODA
                         * variante aérea (incl. Spin Ground Pound). */
                        if (bm_freeze && rw[0] < 0.01f) {
                            rw[0] = 1.0f;
                            rw[1] = 0.0f;
                            rw[2] = 0.0f;
                            rw[3] = 0.0f;
                        }
                    }

                    /* Rate de animación cada frame: el puppet nunca pasa
                     * por MarioWalk::changeSpeed (que es lo que pone el
                     * rate correcto al correr), así que sin esto iría en
                     * cámara lenta con el rate del último cambio. */
                    if (rx != nullptr && g_off_framectrl >= 0 &&
                        g_off_rate >= 0) {
                        void* rc = field_ptr(rx, g_off_framectrl);
                        if (rc != nullptr) {
                            float* prate = reinterpret_cast<float*>(
                                reinterpret_cast<uint8_t*>(rc) +
                                static_cast<uint32_t>(g_off_rate));
                            *prate = pdata->anim_rate;
                            /* Frame exacto del emisor en animaciones
                             * aereas: la voltereta arranca sincronizada
                             * (HipDropStart dura ~15 frames). */
                            if (sf_str_equal24(pdata->anim_name, "HipDropStart") ||
                                sf_str_equal24(pdata->anim_name, "JumpBack") ||
                                sf_str_equal24(pdata->anim_name, "WallJump") ||
                                sf_str_equal24(pdata->anim_name, "Jump2")) {
                                *reinterpret_cast<float*>(
                                    reinterpret_cast<uint8_t*>(rc) +
                                    static_cast<uint32_t>(g_off_rate) +
                                    4u) = pdata->anim_frame;
                            }
                        }
                    }

                    /* Diagnóstico de acción aérea congelada: en los frames
                     * 2/5/15 del congelado, loguear el frame del FrameCtrl
                     * (mFrame = mRate + 4, ambos f32), el grupo activo, el
                     * byte de freeze y el BCK actual — para confirmar que
                     * el frame avanza y ver cuándo/cómo cambia el grupo. */
                    if (s_remote_anim_frozen[slot] && rx != nullptr &&
                        g_off_framectrl >= 0 && g_off_rate >= 0) {
                        if (s_remote_aerial_frames[slot] < 60) {
                            s_remote_aerial_frames[slot]++;
                        }
                        const int32_t af = s_remote_aerial_frames[slot];
                        if ((af == 2 || af == 5 || af == 15) &&
                            s_core != nullptr && s_core->log != nullptr) {
                            void* rc = field_ptr(rx, g_off_framectrl);
                            int fval = -1;
                            if (rc != nullptr) {
                                fval = static_cast<int>(
                                    *reinterpret_cast<float*>(
                                        reinterpret_cast<uint8_t*>(rc) +
                                        static_cast<uint32_t>(g_off_rate) +
                                        4u));
                            }
                            int fzv = -1;
                            if (g_off_anim_frozen >= 0) {
                                const uint8_t* fp =
                                    reinterpret_cast<const uint8_t*>(ractor) +
                                    static_cast<uint32_t>(g_off_anim_frozen);
                                fzv = *fp;
                            }
                            const char* cgrp = actor_current_group_name(ractor);
                            const char* cbck = actor_current_bck_name(ractor);
                            char msg[240];
                            int p = 0;
                            const char* pre = "[starlight] RX_AERIAL slot=";
                            while (*pre != '\0' && p < 199) { msg[p++] = *pre++; }
                            msg[p++] = static_cast<char>('0' + slot);
                            const char* mid = " n=";
                            while (*mid != '\0' && p < 199) { msg[p++] = *mid++; }
                            {
                                char tmp[4]; int t = 0; int v = af;
                                if (v == 0) { tmp[t++] = '0'; }
                                while (v > 0 && t < 4) { tmp[t++] = static_cast<char>('0' + (v % 10)); v /= 10; }
                                while (t > 0) { msg[p++] = tmp[--t]; }
                            }
                            const char* mid2 = " frame=";
                            while (*mid2 != '\0' && p < 199) { msg[p++] = *mid2++; }
                            if (fval < 0) {
                                msg[p++] = 'n'; msg[p++] = 'u'; msg[p++] = 'l'; msg[p++] = 'l';
                            } else {
                                char tmp[12]; int t = 0; int v = fval;
                                if (v == 0) { tmp[t++] = '0'; }
                                while (v > 0 && t < 12) { tmp[t++] = static_cast<char>('0' + (v % 10)); v /= 10; }
                                while (t > 0) { msg[p++] = tmp[--t]; }
                            }
                            const char* mid3 = " fz=";
                            while (*mid3 != '\0' && p < 199) { msg[p++] = *mid3++; }
                            msg[p++] = static_cast<char>('0' + (fzv < 0 ? 0 : fzv));
                            const char* mid4 = " cur=";
                            while (*mid4 != '\0' && p < 199) { msg[p++] = *mid4++; }
                            const char* cg = cgrp != nullptr ? cgrp : "?";
                            while (*cg != '\0' && p < 199) { msg[p++] = *cg++; }
                            const char* mid5 = " bck=";
                            while (*mid5 != '\0' && p < 199) { msg[p++] = *mid5++; }
                            const char* cb = cbck != nullptr ? cbck : "?";
                            while (*cb != '\0' && p < 239) { msg[p++] = *cb++; }
                            /* Pesos reales del puppet (rw[0..3] *10) para
                             * ver si llegan residuales de "基本". */
                            const char* mid6 = " w=";
                            while (*mid6 != '\0' && p < 239) { msg[p++] = *mid6++; }
                            if (rw != nullptr) {
                                for (int wi = 0; wi < 4 && p < 238; ++wi) {
                                    int wv = static_cast<int>(rw[wi] * 10.0f);
                                    if (wi > 0) { msg[p++] = ','; }
                                    char tmp[8]; int t = 0;
                                    if (wv == 0) { tmp[t++] = '0'; }
                                    while (wv > 0 && t < 8) { tmp[t++] = static_cast<char>('0' + (wv % 10)); wv /= 10; }
                                    while (t > 0) { msg[p++] = tmp[--t]; }
                                }
                            } else {
                                msg[p++] = 'n'; msg[p++] = 'u'; msg[p++] = 'l'; msg[p++] = 'l';
                            }
                            msg[p] = '\0';
                            s_core->log(s_mod, msg);
                        }
                    }

                    /* Walk speed index: MarioAnimator::update() deriva el
                     * estado de caminata de este índice; sin sincronizar,
                     * el puppet hace el gesto de frenado incorrecto al
                     * parar (mTargetWalkSpeedIndex se desincroniza). */
                    uint8_t* rwi = actor_walk_index(ractor);
                    if (rwi != nullptr) {
                        *rwi = pdata->walk_speed_index;
                    }

                    /* Orientación 3D del emisor (mFrontVec/mHeadVec):
                     * evita que el puppet mire/gire fijo hacia un lado. */
                    Vec3f* rf = actor_front_vec(ractor);
                    if (rf != nullptr) {
                        rf->x = pdata->front_vec.x;
                        rf->y = pdata->front_vec.y;
                        rf->z = pdata->front_vec.z;
                    }
                    Vec3f* rh = actor_head_vec(ractor);
                    if (rh != nullptr) {
                        rh->x = pdata->head_vec.x;
                        rh->y = pdata->head_vec.y;
                        rh->z = pdata->head_vec.z;
                    }

                    /* mJumpVec del emisor: isRising() verdadero en el
                     * puppet → procJump no llama stopAnimation y la
                     * animación aérea no revierte a "基本". */
                    Vec3f* rjv = actor_jump_vec(ractor);
                    if (rjv != nullptr) {
                        rjv->x = pdata->jump_vec.x;
                        rjv->y = pdata->jump_vec.y;
                        rjv->z = pdata->jump_vec.z;
                    }

                    /* changeAnimation con doble verificación: se prefiere el
                     * nombre de GRUPO (changeAnimation lo trata primero, con
                     * fallback a BCK): así salto/giro/agacharse se replican
                     * sin hardcodear nombres. El BCK queda de respaldo si el
                     * grupo viene vacío. Se invoca si `want` difiere del
                     * nombre cacheado O del grupo activo REAL del puppet:
                     * la máquina de estados propia del puppet (controlMain,
                     * input NONE) puede pisar/revertir la animación aérea a
                     * "基本" entre frames, y sin esta segunda comprobación el
                     * pose del emisor nunca se reafirma. La caché solo se
                     * actualiza si remote_change_anim devuelve true (fallo
                     * transitorio → reintento en el frame siguiente). */
                    if (want[0] != '\0') {
                        /* Backflip desde SquatWait: el emisor ya está en
                         * JumpBack (grupo しゃがみジャンプ) pero el puppet
                         * sigue en しゃがみ基本 (el cambio de grupo se
                         * perdió). Forzar la transición: descongelar →
                         * changeAnimation(want) → pesos [1,0,0,0] →
                         * recongelar + mBaseMtxForced. */
                        if (sf_str_equal24(pdata->anim_name, "JumpBack") &&
                            sf_str_equal24(want, "しゃがみジャンプ")) {
                            const char* fg = actor_current_group_name(ractor);
                            if (fg != nullptr &&
                                sf_str_equal24(fg, "しゃがみ基本")) {
                                actor_set_anim_frozen(ractor, false);
                                s_remote_anim_frozen[slot] = false;
                                if (remote_change_anim(ractor, want)) {
                                    sf_strncpy24(s_remote_anim_name[slot], want);
                                }
                                XanimePlayer* fx = actor_xanime(ractor);
                                float* fw = actor_weights(fx);
                                if (fw != nullptr) {
                                    fw[0] = 1.0f; fw[1] = 0.0f;
                                    fw[2] = 0.0f; fw[3] = 0.0f;
                                }
                                actor_set_anim_frozen(ractor, true);
                                s_remote_anim_frozen[slot] = true;
                                s_remote_aerial_frames[slot] = 0;
                                if (g_off_forced_base_mtx >= 0 &&
                                    g_off_base_mtx_forced >= 0) {
                                    *(uint8_t*)(
                                        reinterpret_cast<uint8_t*>(ractor) +
                                        static_cast<uint32_t>(
                                            g_off_base_mtx_forced)) = 1;
                                }
                            }
                        }
                        /* Replicación de la matriz base del emisor
                         * (rotación 3x3 de mBaseMtx) durante acciones
                         * aéreas congeladas: con mBaseMtxForced
                         * activo, calcAndSetBaseMtx (MarioActor.cpp:
                         * 2110-2112) toma mForcedBaseMtx como base y
                         * extrae de él mHeadVec/mFrontVec, así la
                         * voltereta de 360° (JumpBack), el giro
                         * (HipDropStart) y la inclinación (WallJump)
                         * del emisor se reproducen en el puppet. La
                         * traslación se pone a la posición del
                         * puppet porque la rama forced la copia a
                         * mPosition (línea 2144). Se limpia al
                         * aterrizar (el juego ya lo pone a false al
                         * final de calcAndSetBaseMtx, línea 2395,
                         * pero se fuerza por seguridad). */
                        if (g_off_forced_base_mtx >= 0 &&
                            g_off_base_mtx_forced >= 0) {
                            uint8_t* rmem =
                                reinterpret_cast<uint8_t*>(ractor);
                            float* fb = reinterpret_cast<float*>(
                                rmem +
                                static_cast<uint32_t>(g_off_forced_base_mtx));
                            if (bm_freeze) {
                                /* Suavizado 60 Hz: lerp alfa=0.45 hacia la
                                 * rotación del emisor y re-ortonormalizar los
                                 * 3 ejes antes de escribir mForcedBaseMtx
                                 * (evita el salto de los paquetes ~20 Hz). */
                                float* sr = s_smooth_rot[slot];
                                const float sa = 0.45f;
                                sr[0] += (pdata->basemtx_rot[0] - sr[0]) * sa;
                                sr[1] += (pdata->basemtx_rot[1] - sr[1]) * sa;
                                sr[2] += (pdata->basemtx_rot[2] - sr[2]) * sa;
                                sr[3] += (pdata->basemtx_rot[3] - sr[3]) * sa;
                                sr[4] += (pdata->basemtx_rot[4] - sr[4]) * sa;
                                sr[5] += (pdata->basemtx_rot[5] - sr[5]) * sa;
                                sr[6] += (pdata->basemtx_rot[6] - sr[6]) * sa;
                                sr[7] += (pdata->basemtx_rot[7] - sr[7]) * sa;
                                sr[8] += (pdata->basemtx_rot[8] - sr[8]) * sa;
                                /* Gram-Schmidt: eje X normalizado; eje Y
                                 * ortogonalizado a X; eje Z ortogonalizado a
                                 * X e Y. */
                                float ox = sr[0], oy = sr[1], oz = sr[2];
                                float n = sf_sqrt(ox*ox + oy*oy + oz*oz);
                                if (n > 1e-6f) { ox /= n; oy /= n; oz /= n; }
                                float ax = sr[3], ay = sr[4], az = sr[5];
                                float d = ox*ax + oy*ay + oz*az;
                                ax -= d*ox; ay -= d*oy; az -= d*oz;
                                n = sf_sqrt(ax*ax + ay*ay + az*az);
                                if (n > 1e-6f) { ax /= n; ay /= n; az /= n; }
                                float bx = sr[6], by = sr[7], bz = sr[8];
                                d = ox*bx + oy*by + oz*bz;
                                bx -= d*ox; by -= d*oy; bz -= d*oz;
                                d = ax*bx + ay*by + az*bz;
                                bx -= d*ax; by -= d*ay; bz -= d*az;
                                n = sf_sqrt(bx*bx + by*by + bz*bz);
                                if (n > 1e-6f) { bx /= n; by /= n; bz /= n; }
                                fb[0] = ox; fb[1] = oy; fb[2] = oz;
                                fb[4] = ax; fb[5] = ay; fb[6] = az;
                                fb[8] = bx; fb[9] = by; fb[10] = bz;
                                fb[3] = pdata->current_pos.x;
                                fb[7] = pdata->current_pos.y;
                                fb[11] = pdata->current_pos.z;
                                *(uint8_t*)(rmem + static_cast<uint32_t>(
                                    g_off_base_mtx_forced)) = 1;
                            } else {
                                *(uint8_t*)(rmem + static_cast<uint32_t>(
                                    g_off_base_mtx_forced)) = 0;
                                /* Sembrar la rotación suavizada con la del
                                 * emisor para que el próximo congelado
                                 * arranque desde ahí (sin rampa). */
                                s_smooth_rot[slot][0] = pdata->basemtx_rot[0];
                                s_smooth_rot[slot][1] = pdata->basemtx_rot[1];
                                s_smooth_rot[slot][2] = pdata->basemtx_rot[2];
                                s_smooth_rot[slot][3] = pdata->basemtx_rot[3];
                                s_smooth_rot[slot][4] = pdata->basemtx_rot[4];
                                s_smooth_rot[slot][5] = pdata->basemtx_rot[5];
                                s_smooth_rot[slot][6] = pdata->basemtx_rot[6];
                                s_smooth_rot[slot][7] = pdata->basemtx_rot[7];
                                s_smooth_rot[slot][8] = pdata->basemtx_rot[8];
                            }
                        }
                        const char* cur_grp = actor_current_group_name(ractor);
                        /* Animación simple (group_name vacío): el grupo del
                          * puppet no cambia entre simples, así que la
                          * verificación contra el grupo real no detecta nada;
                          * se compara además contra el BCK REAL del puppet
                          * (mCurrentBckName) para reafirmar "ジャンプB",
                          * "壁ジャンプ", "ヒップドロップ"... si su controlMain
                          * los pisó. */
                        const bool simple = pdata->group_name[0] == '\0';
                        const char* cur_bck =
                            simple ? actor_current_bck_name(ractor) : nullptr;
                        /* Las 4 acciones aéreas se detectan por el BCK ASCII
                         * (pdata->anim_name: Jump2/JumpBack/WallJump/
                         * HipDropStart/HipDrop/HipDropLand), porque
                         * group_name viene en Shift-JIS japonés. Si el puppet
                         * volvió a "基本" (o cualquier grupo ≠ want) mientras
                         * el emisor sigue en la acción aérea, se re-aplica. */
                        const bool aerial =
                            is_aerial_action_anim(pdata->anim_name);
                        /* Mientras el puppet esté CONGELADO en una acción
                         * aérea, su grupo/BCK no pueden cambiar (todos los
                         * changeAnimation son no-op), así que la segunda y
                         * tercera verificación no aportan nada y evitarían
                         * llamar remote_change_anim una y otra vez para la
                         * misma acción. Solo se re-aplica si el nombre
                         * cacheado difiere de `want`. */
                        const bool need_apply =
                            !sf_str_equal24(want, s_remote_anim_name[slot]) ||
                            (!s_remote_anim_frozen[slot] &&
                             ((cur_grp != nullptr &&
                               !sf_str_equal24(want, cur_grp)) ||
                              (cur_bck != nullptr &&
                               !sf_str_equal24(want, cur_bck))));
                        if (need_apply) {
                            /* Acción aérea (wall jump / backflip / 2.º del
                             * triple / ground pound): forzar on_ground=0 en
                             * el puppet ANTES de re-aplicar, para que
                             * MarioAnimator::update() (línea 296:
                             * isAnimationRunSimple + onGround →
                             * stopAnimation(nullptr)) no cancele la
                             * animación por creer que sigue en el suelo
                             * (desfase del paquete a 20 Hz vs motor a 60). */
                            if (aerial || is_aerial_action_anim(want) ||
                                is_aerial_action_anim(pdata->group_name)) {
                                actor_set_on_ground_bit(ractor, false);
                            }
                            /* Log compacto de verificación (rate-limited al
                             * cambiar want): confirma en client.log/host.log
                             * si el puppet mantuvo el grupo o volvió a 基本. */
                            if (!sf_str_equal24(want, s_last_rx_anim)) {
                                sf_strncpy24(s_last_rx_anim, want);
                                if (s_core != nullptr && s_core->log != nullptr) {
                                    char msg[160];
                                    int p = 0;
                                    const char* pre = "[starlight] RX_ANIM want=";
                                    while (*pre != '\0' && p < 159) { msg[p++] = *pre++; }
                                    const char* nm = want;
                                    while (*nm != '\0' && p < 120) { msg[p++] = *nm++; }
                                    const char* mid = " bck=";
                                    while (*mid != '\0' && p < 159) { msg[p++] = *mid++; }
                                    const char* bk = pdata->anim_name;
                                    while (*bk != '\0' && p < 145) { msg[p++] = *bk++; }
                                    const char* mid2 = " cur=";
                                    while (*mid2 != '\0' && p < 159) { msg[p++] = *mid2++; }
                                    const char* cg = cur_grp != nullptr ? cur_grp : "?";
                                    while (*cg != '\0' && p < 159) { msg[p++] = *cg++; }
                                    msg[p++] = ' ';
                                    msg[p++] = 'o'; msg[p++] = 'g'; msg[p++] = '=';
                                    msg[p++] = r_on_ground ? '1' : '0';
                                    msg[p] = '\0';
                                    s_core->log(s_mod, msg);
                                }
                            }
                            /* Aplicación con freeze: para una acción aérea
                             * se descongela → changeAnimation → se
                             * recongela, así la máquina de estados propia
                             * del puppet no puede revertirla a "基本" en
                             * los frames siguientes y remote_change_anim
                             * NO se vuelve a llamar para la misma acción
                             * (need_apply ya no se dispara congelado). */
                             /* Freeze mientras el puppet este en el aire:
                              * todos los saltos hacen la pirueta al inicio y
                              * pasan a Fall en la segunda mitad; si se
                              * descongela al cambiar a Fall, el
                              * Mario::update() del puppet la cancela al
                              * instante y corta el final del salto.
                              * Regla: congelado en el aire (!r_on_ground ||
                              * jumping) salvo want basico/squat-basico/
                              * SquatWait. Cada cambio de want en el aire:
                              * descongelar -> remote_change_anim ->
                              * recongelar. Al aterrizar (want basico):
                              * descongelar. */
                             const bool in_air = !r_on_ground || pdata->jumping;
                             const bool want_ground_grp =
                                 sf_str_equal24(want, "基本") ||
                                 sf_str_equal24(want, "しゃみ基本");
                             const bool freeze_air =
                                 in_air && !want_ground_grp &&
                                 !sf_str_equal24(pdata->anim_name, "SquatWait") &&
                                 g_off_anim_frozen >= 0;
                             actor_set_anim_frozen(ractor, false);
                             s_remote_anim_frozen[slot] = false;
                             if (remote_change_anim(ractor, want)) {
                                 sf_strncpy24(s_remote_anim_name[slot], want);
                                 if (freeze_air) {
                                     actor_set_anim_frozen(ractor, true);
                                     s_remote_anim_frozen[slot] = true;
                                     s_remote_aerial_frames[slot] = 0;
                                 }
                                 /* runNextAnimation() puede sobrescribir
                                  * los pesos con los defaults del grupo:
                                  * re-imponer rw[0]=1.0 si esta frame
                                  * congela en el aire (Spin Ground Pound
                                  * viene del Giro Estrella). */
                                 if (bm_freeze) {
                                     XanimePlayer* fw = actor_xanime(ractor);
                                     float* wv = actor_weights(fw);
                                     if (wv != nullptr) {
                                         wv[0] = 1.0f; wv[1] = 0.0f;
                                         wv[2] = 0.0f; wv[3] = 0.0f;
                                     }
                                 }
                             }
                            /* Mantener anim_state coherente para el logging. */
                            if (sf_str_equal24(pdata->anim_name, "ジャンプ") ||
                                sf_str_equal24(pdata->anim_name, "ジャンプC") ||
                                sf_str_equal24(pdata->anim_name, "落下")) {
                                s_remote_anim_state[slot] = 2;
                            } else {
                                s_remote_anim_state[slot] = 0;
                            }
                        }
                    } else if (s_remote_anim_frozen[slot]) {
                        /* El emisor ya no envía animación y el puppet sigue
                         * congelado: descongelar para reanudar su lógica
                         * propia (evita quedar clavado en la pose aérea). */
                        actor_set_anim_frozen(ractor, false);
                        s_remote_anim_frozen[slot] = false;
                        s_remote_aerial_frames[slot] = 0;
                    }
                }
            } else {
                /* Jugador inactivo — eliminar actor si existe. */
                if (s_remote_actors[slot] != nullptr &&
                    s_player_service != nullptr && s_mod != nullptr) {
                    s_player_service->remove(s_mod, s_remote_actors[slot]);
                    s_remote_actors[slot] = nullptr;
                    s_remote_anim_state[slot] = -1;
                    s_remote_anim_frozen[slot] = false;
                    s_remote_aerial_frames[slot] = 0;
                }
            }
        }
    }
}

/* ── Inicialización del módulo ───────────────────────────────── */

static int32_t starlight_start(const LumaCore* core, const LumaMod* self) {
    if (core == nullptr) return 0;

    /* Guardar referencias. */
    s_core = core;
    s_mod = self;

    /* ── Diagnóstico: mod inicio ──────────────────────────── */
    if (core->log != nullptr) {
        core->log(self, "[starlight] mod start");
    }

    /* ── Opciones de mods ──────────────────────────────────── */
    bool is_host = false;
    {
        char buf[16];
        int64_t len = s_mods_service != nullptr && s_mods_service->option != nullptr
            ? s_mods_service->option(s_mod, "is_host", buf, sizeof(buf))
            : -1;
        if (len > 0) {
            is_host = (buf[0] == '1' || buf[0] == 't' || buf[0] == 'T');
        }
    }

    /* IP remota: por defecto 127.0.0.1 si la opcion retorna vacio.
     * IMPORTANTE: copiar el valor ANTES de cualquier llamada a core->log(),
     * porque la opcion() de s_mods_service puede devolver un puntero a un
     * buffer interno compartido que se corrompe durante la construccion
     * del mensaje de log (el mensaje mismo usa el mismo buffer interno). */
    static char s_remote_ip_persistent[48] = "127.0.0.1";
    const char* remote_ip = s_remote_ip_persistent;
    {
        char buf[48];
        int64_t len = s_mods_service != nullptr && s_mods_service->option != nullptr
            ? s_mods_service->option(s_mod, "remote_ip", buf, sizeof(buf))
            : -1;
        if (len > 0 && len < 48) {
            /* Copiar inmediatamente a buffer persistente, antes de loguear. */
            int i = 0;
            while (buf[i] != '\0' && i < 47) { s_remote_ip_persistent[i] = buf[i]; ++i; }
            s_remote_ip_persistent[i] = '\0';
        }
        /* Si len <= 0 o i == 0, s_remote_ip_persistent mantiene "127.0.0.1". */
    }

    uint16_t port = 9000;
    {
        char buf[16];
        int64_t len = s_mods_service != nullptr && s_mods_service->option != nullptr
            ? s_mods_service->option(s_mod, "port", buf, sizeof(buf))
            : -1;
        if (len > 0) {
            int val = 0;
            int i = 0;
            int sign = 1;
            if (buf[0] == '-') { sign = -1; ++i; }
            else if (buf[0] == '+') { ++i; }
            while (buf[i] >= '0' && buf[i] <= '9' && i < 15) {
                val = val * 10 + (buf[i] - '0');
                ++i;
            }
            int p = sign * val;
            if (p > 0 && p < 65536) port = static_cast<uint16_t>(p);
        }
    }

    /* ── Diagnóstico: opciones leídas ─────────────────────── */
    if (core->log != nullptr) {
        char msg[128];
        int pos = 0;
        const char* prefix = "[starlight] opts: ";
        while (prefix[pos] != '\0' && pos < 127) { msg[pos] = prefix[pos]; ++pos; }
        msg[pos++] = 'i'; msg[pos++] = 's'; msg[pos++] = '_';
        msg[pos++] = 'h'; msg[pos++] = 'o'; msg[pos++] = 's'; msg[pos++] = '=';
        msg[pos++] = is_host ? '1' : '0';
        msg[pos++] = ' ';
        msg[pos++] = 'r'; msg[pos++] = 'i'; msg[pos++] = 'p'; msg[pos++] = '=';
        const char* rip = remote_ip;
        while (*rip != '\0' && pos < 120) { msg[pos++] = *rip++; }
        msg[pos++] = ' ';
        msg[pos++] = 'p'; msg[pos++] = 'o'; msg[pos++] = 'r'; msg[pos++] = 't'; msg[pos++] = '=';
        // simple decimal encoding for port (max 65535 = 5 digits)
        uint16_t pvals = port;
        char digits[8];
        int dpos = 0;
        if (pvals == 0) { digits[dpos++] = '0'; }
        else {
            char tmp[8]; int tpos = 0;
            uint16_t v = pvals;
            while (v > 0 && tpos < 7) { tmp[tpos++] = (char)('0' + (v % 10)); v /= 10; }
            while (tpos > 0 && dpos < 7) { msg[pos++] = tmp[--tpos]; }
        }
        msg[pos] = '\0';
        core->log(self, msg);
    }

    /* ── Diagnóstico: offsets de la cadena de animación ─────
     * Los campos son opcionales (LUMA_OPTIONAL); si alguno no
     * resuelve queda -1 y esa parte se desactiva en silencio.
     * Este log one-shot permite verificar qué resolvió. */
    if (core->log != nullptr) {
        char msg[384];
        int pos = 0;
        const char* prefix = "[starlight] offs:";
        while (prefix[pos] != '\0' && pos < 223) { msg[pos] = prefix[pos]; ++pos; }
        const char* labels[22] = { " mario=", " manim=", " xanim=", " curanim=",
                                   " stick=", " w=", " mov=", " ongbit=",
                                   " fc=", " rate=", " widx=", " front=",
                                   " head=", " jmpbit=", " hipdrop=",
                                   " walljmp=", " squat=", " frozen=",
                                   " jumpvec=", " basemtx=", " frcdmtx=",
                                   " mtxfrc=" };
        int32_t vals[22] = { g_off_mario, g_off_mario_anim, g_off_xanime,
                             g_off_cur_anim, g_off_stick,
                             g_off_weights, g_off_movestates,
                             g_off_onground_bit, g_off_framectrl,
                             g_off_rate, g_off_walk_index,
                             g_off_front_vec, g_off_head_vec,
                             g_off_jumping_bit, g_off_hipdrop_bit,
                             g_off_walljump_bit, g_off_squat_bit,
                             g_off_anim_frozen, g_off_jump_vec,
                             g_off_base_mtx, g_off_forced_base_mtx,
                             g_off_base_mtx_forced };
        for (int i = 0; i < 22 && pos < 380; ++i) {
            const char* lb = labels[i];
            while (*lb != '\0' && pos < 382) { msg[pos++] = *lb++; }
            pos = append_i32(msg, 384, pos, vals[i]);
        }
        msg[pos] = '\0';
        core->log(self, msg);
    }

    /* ── Inicializar red ───────────────────────────────────── */
    if (!starlight::net::starlight_net_init(s_mod, s_core, s_net_service,
                                            is_host, port, remote_ip)) {
        if (!is_host) {
            starlight::net::starlight_net_init(s_mod, s_core, s_net_service,
                                               false, 9000, remote_ip);
        }
    }

    /* ── Inicializar jugadores ─────────────────────────────── */
    starlight::net::InterpolationConfig config;
    config.lerp_speed = 8.0f;
    config.timeout_ms = 3000;
    config.snap_threshold = 400.0f;
    starlight::net::player_init(config);
    starlight::net::player_register_local(is_host ? 0 : 1, "Player");

    /* ── Resetear estado de actores ────────────────────────── */
    s_local_actor_valid = false;
    s_prev_local_actor = nullptr;
    s_dt = 1.0f / 60.0f;
    s_elapsed_ms = 0;
    for (int i = 0; i < starlight::net::MAX_PLAYERS; ++i) {
        s_remote_actors[i] = nullptr;
        s_remote_anim_state[i] = -1;
        s_remote_anim_name[i][0] = '\0';
        s_remote_was_airborne[i] = false;
        s_remote_anim_frozen[i] = false;
        s_remote_aerial_frames[i] = 0;
    }
    s_last_sent_anim[0] = '\0';
    s_last_rx_anim[0] = '\0';

    /* ── Registrar callback de tiempo (on_frame) ───────────── */
    if (s_time_service != nullptr && s_time_service->on_frame != nullptr) {
        s_time_service->on_frame(s_mod,
                                 starlight_frame_callback,
                                 reinterpret_cast<void*>(0x1u));
    }
    return 0;
}

/* ── Limpieza del módulo ─────────────────────────────────────── */

static void starlight_stop(void) {
    /* ── Eliminar actores remotos ──────────────────────────── */
    if (s_player_service != nullptr && s_mod != nullptr) {
        for (int i = 0; i < starlight::net::MAX_PLAYERS; ++i) {
            if (s_remote_actors[i] != nullptr) {
                s_player_service->remove(s_mod, s_remote_actors[i]);
                s_remote_actors[i] = nullptr;
            }
        }
    }

    /* ── Cancelar callback de tiempo ───────────────────────── */
    if (s_time_service != nullptr && s_time_service->on_frame != nullptr) {
        s_time_service->on_frame(s_mod, nullptr, nullptr);
    }

    /* ── Limpiar red ───────────────────────────────────────── */
    starlight::net::starlight_net_cleanup(s_mod, s_net_service);

    /* ── Limpiar jugadores ─────────────────────────────────── */
    starlight::net::player_cleanup();

    /* ── Resetear estado ───────────────────────────────────── */
    s_local_actor_valid = false;
    s_prev_local_actor = nullptr;
    s_dt = 1.0f / 60.0f;
    for (int i = 0; i < starlight::net::MAX_PLAYERS; ++i) {
        s_remote_actors[i] = nullptr;
        s_remote_anim_state[i] = -1;
        s_remote_anim_name[i][0] = '\0';
        s_remote_was_airborne[i] = false;
        s_remote_anim_frozen[i] = false;
        s_remote_aerial_frames[i] = 0;
    }
    s_last_sent_anim[0] = '\0';
    s_last_rx_anim[0] = '\0';
}

/* ── Tabla de imports ────────────────────────────────────────── */

static const LumaImport s_imports[] = {
    /* Servicios de LumaCore */
    LUMA_SERVICE(s_net_service, "net.local", "1.4"),
    LUMA_SERVICE(s_player_service, "player", "1.1"),
    LUMA_SERVICE(s_time_service, "time", "1.0"),
    LUMA_SERVICE(s_mods_service, "mods", "1.0"),

    /* Funciones del juego */
    LUMA_FUNCTION(s_get_player_actor_fn,
                  "MarioAccess::getPlayerActor", "MarioActor *()"),
    /* La firma debe coincidir EXACTAMENTE con la del juego (incluidos los
     * espacios antes de '*'): el comparador es literal. Verificado en los
     * logs: "sus firmas: void(const char *, const char *)". */
    LUMA_FUNCTION(s_change_anim_fn,
                  "MarioActor::changeAnimation", "void(const char *, const char *)"),

    /* Campos offset del actor */
    LUMA_FIELD(g_off_pos, "LiveActor.mPosition", "Vec3f"),
    LUMA_FIELD(g_off_rot, "LiveActor.mRotation", "Vec3f"),

    /* Campos opcionales: si no resuelven, el slot queda -1 y se omiten
     * (LUMA_OPTIONAL evita que el fallo rechace todo el módulo, error 505). */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "LiveActor.mVelocity", "Vec3f",
     &g_off_vel, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "LiveActor.mGravity", "Vec3f",
     &g_off_grav, 0, 0, 0},

    /* Campos para la animación del actor remoto (stick virtual +
     * validación de changeAnimation). Todos opcionales. */
    /* El type text de los punteros lleva espacio antes del '*': así lo
     * escribe libclang (fullyQualified) y así lo confirma la autodescripción
     * del juego (p. ej. "const char *", "AreaObjContainer *()"). */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "MarioActor.mMario", "Mario *",
     &g_off_mario, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "MarioActor.mMarioAnim", "MarioAnimator *",
     &g_off_mario_anim, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "MarioActor.mAnimationFrozen", "bool",
     &g_off_anim_frozen, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario.mJumpVec", "Vec3f",
     &g_off_jump_vec, 0, 0, 0},
    /* Matriz base del actor (rotación de acciones aéreas) y su
     * variante forzada + flag. Todos opcionales: si no resuelven, la
     * replicación de rotación se omite en silencio. */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "MarioActor.mBaseMtx", "Mtx34f",
     &g_off_base_mtx, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "MarioActor.mForcedBaseMtx", "Mtx34f",
     &g_off_forced_base_mtx, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "MarioActor.mBaseMtxForced", "bool",
     &g_off_base_mtx_forced, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "MarioAnimator.mXanimePlayer", "XanimePlayer *",
     &g_off_xanime, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "XanimePlayer.mCurrentAnimation",
     "const XanimeGroupInfo *", &g_off_cur_anim, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario.mStickPos", "Vec3f",
     &g_off_stick, 0, 0, 0},
    /* Pesos de blend del XanimePlayer (replicación directa de animación).
     * El type text de un campo array es el del ELEMENTO (gen_types.py:
     * "an array: its element's text"; el count vive en un atributo aparte
     * de la fila), y los aliases se conservan escritos (f32, no float).
     * Si no resuelve, se omite en silencio: la animación se replica igual,
     * solo falta el blend fino. */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "XanimePlayer.mWeights", "f32",
     &g_off_weights, 0, 0, 0},
    /* Offset de Mario.mMovementStates: los records anidados se escriben
     * con su nombre cualificado completo (Mario::MovementStates, no
     * MovementStates — ver LumaTypes/bindField y tests bits.c). */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario.mMovementStates",
     "Mario::MovementStates", &g_off_movestates, 0, 0, 0},
    /* Bitfield onGround: firma "<tipo> : <ancho>" tal cual la escribe el
     * generador; el slot recibe la posición en BITS (no un offset en
     * bytes). Se lee/escribe con LUMA_BITS_GET/SET sobre el inicio de
     * MovementStates. Si no resuelve, el receptor cae al respaldo con
     * velocity.y. */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario::MovementStates.onGround",
     "unsigned int : 1", &g_off_onground_bit, 0, 0, 0},

    /* ── Refinamiento visual (fase 2) ── */
    /* mFrameCtrl: puntero a XanimeFrameCtrl (hereda de FrameCtrl sin
     * vptr, así que el offset de mRate es directo). */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "XanimePlayer.mFrameCtrl",
     "XanimeFrameCtrl *", &g_off_framectrl, 0, 0, 0},
    /* mRate: se resuelve por HERENCIA vía lookIn (FrameCtrl.mRate). El
     * type text usa el alias f32 tal cual lo escribe el generador. */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "FrameCtrl.mRate",
     "f32", &g_off_rate, 0, 0, 0},
    /* mTargetWalkSpeedIndex (u8): índice del walk state del animator. */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario.mTargetWalkSpeedIndex",
     "u8", &g_off_walk_index, 0, 0, 0},
    /* Orientación 3D del local (el type text de los arrays/structs se
     * conserva escrito: Vec3f, no float[3]). */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario.mFrontVec",
     "Vec3f", &g_off_front_vec, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario.mHeadVec",
     "Vec3f", &g_off_head_vec, 0, 0, 0},
    /* Bitfield jumping: misma firma "<tipo> : <ancho>" que onGround; el
     * slot recibe la posición en BITS dentro de MovementStates. */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario::MovementStates.jumping",
     "unsigned int : 1", &g_off_jumping_bit, 0, 0, 0},
    /* Bits hipDrop/wallJump/squat (ground pound, wall jump, backflip):
     * mismo patrón que onGround/jumping. El receptor los escribe en el
     * puppet para que su controlMain no cancele esas animaciones. */
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario::MovementStates.hipDrop",
     "unsigned int : 1", &g_off_hipdrop_bit, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario::MovementStates.wallJump",
     "unsigned int : 1", &g_off_walljump_bit, 0, 0, 0},
    {LUMA_IMPORT_FIELD, LUMA_OPTIONAL, "Mario::MovementStates.squat",
     "unsigned int : 1", &g_off_squat_bit, 0, 0, 0},

};

/* ── Exportación del módulo ──────────────────────────────────── */

LUMA_MOD(s_imports, starlight_start, starlight_stop);
