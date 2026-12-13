/**
 * starlight_main.cpp — Punto de entrada del mod Starlight Fusion.
 *
 * Se registra como un mod de Nebula, detecta --host/--join por
 * línea de comandos y se suscribe al evento NEBULA_MOD_EVENT_FRAME
 * para actualizar la red cada frame.
 *
 * LumaPlayerService (luma_player.h v1.1) expone: make, remove, set_drawn.
 *
 * Posición/rotación del jugador local se leen de MarioActor (hereda de
 * LiveActor → mPosition Vec3f, mRotation Vec3f en grados) vía
 * MarioAccess::getPlayerActor().
 *
 * Los jugadores remotos se actualizan escribiendo directamente en
 * MarioActor::mPosition y MarioActor::mRotation.
 */

#include "net/starlight_net.hpp"
#include "net/starlight_player.hpp"
#include "net/starlight_protocol.hpp"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <winsock2.h>
#include <windows.h>

// ── Headers de Nebula (inyectados por el linker del host) ────────

struct LumaMod;
typedef void* LumaActor;

extern "C" {

/* Nebula API — provisto por el host Nebula en tiempo de ejecución */
extern int32_t nebula_mod_subscribe(int32_t event, void* callback, void* user);
extern int32_t nebula_mod_event_count();
extern int32_t nebula_mod_init_wrapper(const LumaMod* mod);
extern const LumaMod* nebula_mod_get_instance();

/* Luma imports — macro LUMA_SERVICE genera la tabla de servicios */
#define LUMA_SERVICE(slot, name, major_minor) \
    { 0, 0, name, major_minor, &slot, 0, 0, 0 }

/* LumaServiceTable — versión base del servicio */
typedef struct LumaServiceTable {
    int32_t (*get_version)(void);
} LumaServiceTable;

/* LumaPlayerInit — definido en luma_player.h como struct con size, input, pad, pos[3], rot[3] */
typedef struct LumaPlayerInit {
    uint32_t size;
    int32_t  input;      /* LumaPlayerInput enum: PAD=0, NONE=1 */
    uint32_t pad;
    float    pos[3];
    float    rot[3];
} LumaPlayerInit;

/*
 * LumaPlayerService — definición fiel a luma_player.h v1.1.
 *
 * make() crea un jugador extra y devuelve su LumaActor (MarioActor*) en *out.
 * remove() destruye el jugador extra.
 * set_drawn() activa las partes renderizables del jugador.
 */
typedef struct LumaPlayerService {
    LumaServiceTable base;
    int32_t (*make)(const LumaMod* mod, const LumaPlayerInit* init, LumaActor* out);
    int32_t (*remove)(const LumaMod* mod, LumaActor player);
    int32_t (*set_drawn)(const LumaMod* mod, LumaActor player, uint32_t parts);
} LumaPlayerService;

/*
 * Slot del servicio de jugadores.
 * LUMA_SERVICE vincula este símbolo a la tabla de imports de Nebula.
 */
static LumaPlayerService g_player_service;
LUMA_SERVICE(g_player_service, "player", "1.1");

/* Bits de renderizado — definido en luma_player.h como (1u << 2) - 1u = 7 */
#define LUMA_PLAYER_DRAWN_ALL ((1u << 2) - 1u)

/*
 * MarioActor / LiveActor — definición mínima para inyección de estado.
 *
 * MarioActor hereda de LiveActor. Los campos de posición y rotación
 * están en LiveActor:
 *   Vec3f mPosition;   /* x, y, z — posición 3D */
 *   Vec3f mRotation;   /* pitch, yaw, roll en grados */
 */
struct Vec3f {
    float x, y, z;
};

class LiveActor {
public:
    Vec3f mPosition;
    Vec3f mRotation;
};

class MarioActor : public LiveActor {
    /* campos adicionales no usados aquí — no son necesarios para sync de posición/rot */
};

/*
 * Acceso al jugador local (MarioActor* del jugador 1).
 * Se importa del host Nebula en tiempo de ejecución.
 */
extern "C" MarioActor* MarioAccess_getPlayerActor();

} /* extern "C" */

/* ── Callback NEBULA_MOD_EVENT_FRAME ──────────────────────────── */

/* Estado de conexión persistente entre frames. */
static LumaActor g_remote_actor = nullptr;
static bool      g_was_connected = false;

static void on_frame(const void* data, void* user) {
    (void)data;
    (void)user;

    if (!starlight::net::starlight_net_is_ready()) return;

    const LumaMod* mod = nebula_mod_get_instance();

    /* ═══════════════════════════════════════════════════════════
     * 1. Leer posición y rotación REALES del jugador local.
     *
     * MarioAccess::getPlayerActor() devuelve MarioActor* del
     * jugador 1 (hereda de LiveActor → mPosition, mRotation).
     * ═══════════════════════════════════════════════════════════ */
    MarioActor* local_actor = MarioAccess_getPlayerActor();
    if (local_actor) {
        /* Copiar la posición y rotación reales del juego */
        starlight::net::Vec3f local_pos = {
            local_actor->mPosition.x,
            local_actor->mPosition.y,
            local_actor->mPosition.z
        };
        starlight::net::Vec3f local_rot = {
            local_actor->mRotation.x,
            local_actor->mRotation.y,
            local_actor->mRotation.z
        };

        /* Actualizar estado local del motor de interpolación */
        starlight::net::player_set_local_state(local_pos, local_rot);

        /* Guardar referencia para inyección si es el jugador remoto */
        if (g_remote_actor == local_actor) {
            /* El jugador local también puede ser un actor remoto en modo host */
        }
    }

    /* ═══════════════════════════════════════════════════════════
     * 2. Enviar estado por red.
     * ═══════════════════════════════════════════════════════════ */
    starlight::net::starlight_net_frame();

    const bool connected = starlight::net::starlight_net_is_connected();

    /* ═══════════════════════════════════════════════════════════
     * 3. Transición: conexión establecida.
     *
     * Crear jugador extra UNA SOLA VEZ cuando se conecta,
     * usando la posición y rotación actual del jugador local.
     * ═══════════════════════════════════════════════════════════ */
    if (connected && !g_was_connected && !g_remote_actor) {
        if (g_player_service.make) {
            LumaPlayerInit init = {};
            init.size = sizeof(LumaPlayerInit);
            init.input = 1;   /* LUMA_PLAYER_INPUT_NONE — controlado por red */
            init.pad = 0;

            if (local_actor) {
                init.pos[0] = local_actor->mPosition.x;
                init.pos[1] = local_actor->mPosition.y;
                init.pos[2] = local_actor->mPosition.z;
                init.rot[0] = local_actor->mRotation.x;
                init.rot[1] = local_actor->mRotation.y;
                init.rot[2] = local_actor->mRotation.z;
            }

            int32_t ret = g_player_service.make(mod, &init, &g_remote_actor);
            if (ret >= 0 && g_remote_actor) {
                /* Activar renderizado completo */
                g_player_service.set_drawn(mod, g_remote_actor, LUMA_PLAYER_DRAWN_ALL);
                ::fprintf(stderr, "[Starlight] Jugador extra creado (handle=%p).\n", g_remote_actor);
            }
        }
    }

    /* ═══════════════════════════════════════════════════════════
     * 4. Transición: desconexión.
     *
     * Eliminar el jugador extra creado.
     * ═══════════════════════════════════════════════════════════ */
    if (!connected && g_was_connected && g_remote_actor) {
        if (g_player_service.remove) {
            g_player_service.remove(mod, g_remote_actor);
            ::fprintf(stderr, "[Starlight] Jugador extra eliminado.\n");
        }
        g_remote_actor = nullptr;
    }

    /* Guardar estado para la próxima transición */
    g_was_connected = connected;

    /* ═══════════════════════════════════════════════════════════
     * 5. Actualizar jugadores remotos: inyectar posición/rotación.
     *
     * Leer las coordenadas interpoladas del jugador remoto
     * desde el motor de interpolación y escribirlas directamente
     * en MarioActor::mPosition y MarioActor::mRotation.
     * ═══════════════════════════════════════════════════════════ */
    if (connected && g_remote_actor) {
        /* Buscar jugador remoto (índice 1, primer jugador extra) */
        starlight::net::PlayerData* remote = starlight::net::player_get(1);
        if (remote && remote->active) {
            /* Inyectar posición y rotación interpoladas en el actor remoto */
            MarioActor* remote_actor_ptr = static_cast<MarioActor*>(g_remote_actor);
            if (remote_actor_ptr) {
                remote_actor_ptr->mPosition.x = remote->current_pos.x;
                remote_actor_ptr->mPosition.y = remote->current_pos.y;
                remote_actor_ptr->mPosition.z = remote->current_pos.z;
                remote_actor_ptr->mRotation.x = remote->current_rot.x;
                remote_actor_ptr->mRotation.y = remote->current_rot.y;
                remote_actor_ptr->mRotation.z = remote->current_rot.z;
            }

            /* Asegurar que sigue visible */
            g_player_service.set_drawn(mod, g_remote_actor, LUMA_PLAYER_DRAWN_ALL);
        }
    }
}

/* ── Utilidades de argumentos ─────────────────────────────────── */

static bool parse_args(int argc, char* argv[],
                       bool* out_host, uint16_t* out_port,
                       char* out_remote_ip, int ip_buf_size) {
    *out_host = false;
    *out_port = 0;
    out_remote_ip[0] = '\0';

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--host") == 0) {
            *out_host = true;
            if (i + 1 < argc) {
                *out_port = (uint16_t)atoi(argv[i + 1]);
                ++i;
            }
            if (*out_port == 0) *out_port = 9000;
        } else if (strcmp(argv[i], "--join") == 0) {
            *out_host = false;
            if (i + 1 < argc) {
                /* Formato: ip:puerto o solo ip */
                const char* colon = strrchr(argv[i + 1], ':');
                if (colon) {
                    int ip_len = (int)(colon - argv[i + 1]);
                    strncpy_s(out_remote_ip, ip_buf_size, argv[i + 1], ip_len);
                    *out_port = (uint16_t)atoi(colon + 1);
                } else {
                    strncpy_s(out_remote_ip, ip_buf_size, argv[i + 1], _TRUNCATE);
                    *out_port = 9000;
                }
                ++i;
            }
            if (*out_port == 0) *out_port = 9000;
        }
    }

    return (*out_port != 0);
}

/* ── Inicialización del mod ──────────────────────────────────── */

static bool g_mod_init = false;

extern "C" {

/**
 * Nebula llama a esta función al cargar el mod.
 * Se usa para registrar servicios, hooks y callbacks.
 */
LUMA_EXPORT int32_t nebula_mod_init_wrapper(const LumaMod* mod) {
    if (g_mod_init) return 0;

    /* Leer argumentos de línea de comandos */
    int argc;
    char** argv = _getargv(&argc);

    bool host_mode = false;
    uint16_t port = 0;
    char remote_ip[64] = {};

    if (!parse_args(argc, argv, &host_mode, &port, remote_ip, sizeof(remote_ip))) {
        /* Sin argumentos: modo host por defecto en puerto 9000 */
        host_mode = true;
        port = 9000;
    }

    _freeenvp(argv);

    /* Inicializar módulo de red */
    if (!starlight::net::starlight_net_init(host_mode, port, remote_ip)) {
        ::fprintf(stderr, "[Starlight] Error al inicializar red.\n");
        return -1;
    }

    /* Suscribirse al evento de frame */
    nebula_mod_subscribe(0, on_frame, nullptr);
    /*
     * NEBULA_MOD_EVENT_FRAME = 0 (primer evento en la enumeración).
     * El callback se ejecutará cada frame, antes del renderizado.
     */

    g_mod_init = true;
    return 0;
}

} /* extern "C" */
