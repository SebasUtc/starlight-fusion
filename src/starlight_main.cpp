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

/* ── Función del juego ───────────────────────────────────────── */

static const LumaFunction* s_get_player_actor_fn = nullptr;

/* ── Estado del jugador local ────────────────────────────────── */

static bool s_local_actor_valid = false;

/* ── Estado de actores remotos ───────────────────────────────── */

static LumaActor s_remote_actors[starlight::net::MAX_PLAYERS];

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

/* Copiar un Vec3f de src a dst (cero memcpy). */
__attribute__((unused)) static void vec3_copy(Vec3f* dst, const Vec3f* src) {
    if (dst == nullptr || src == nullptr) return;
    dst->x = src->x;
    dst->y = src->y;
    dst->z = src->z;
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

    if (local_actor != nullptr && g_off_pos >= 0 && g_off_rot >= 0) {
        Vec3f* pos = actor_get_pos(local_actor);
        Vec3f* rot = actor_get_rot(local_actor);

        if (pos != nullptr && rot != nullptr) {
            starlight::net::Vec3f player_pos{pos->x, pos->y, pos->z};
            starlight::net::Vec3f player_rot{rot->x, rot->y, rot->z};
            starlight::net::player_set_local_state(player_pos, player_rot);
            s_local_actor_valid = true;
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
                        if (g_off_pos >= 0 && pdata->current_pos.x != 0) {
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
                    }
                } else {
                    /* Actor ya existe — actualizar posición/rotación. */
                    uint8_t* mem =
                        reinterpret_cast<uint8_t*>(s_remote_actors[slot]);
                    if (g_off_pos >= 0 && pdata->current_pos.x != 0) {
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
                }
            } else {
                /* Jugador inactivo — eliminar actor si existe. */
                if (s_remote_actors[slot] != nullptr &&
                    s_player_service != nullptr && s_mod != nullptr) {
                    s_player_service->remove(s_mod, s_remote_actors[slot]);
                    s_remote_actors[slot] = nullptr;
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
    s_dt = 1.0f / 60.0f;
    s_elapsed_ms = 0;
    for (int i = 0; i < starlight::net::MAX_PLAYERS; ++i) {
        s_remote_actors[i] = nullptr;
    }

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
    s_dt = 1.0f / 60.0f;
    for (int i = 0; i < starlight::net::MAX_PLAYERS; ++i) {
        s_remote_actors[i] = nullptr;
    }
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

    /* Campos offset del actor */
    LUMA_FIELD(g_off_pos, "LiveActor.mPosition", "Vec3f"),
    LUMA_FIELD(g_off_rot, "LiveActor.mRotation", "Vec3f"),

};

/* ── Exportación del módulo ──────────────────────────────────── */

LUMA_MOD(s_imports, starlight_start, starlight_stop);
