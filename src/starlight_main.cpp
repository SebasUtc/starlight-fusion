/**
 * starlight_main.cpp — Punto de entrada del mod Starlight Fusion.
 *
 * Se registra como un mod de Nebula, detecta --host/--join por
 * línea de comandos y se suscribe al evento NEBULA_MOD_EVENT_FRAME
 * para actualizar la red cada frame.
 */

#include "net/starlight_net.hpp"
#include "net/starlight_player.hpp"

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
extern int32_t nebula_mod_init(const LumaMod* mod);
extern const LumaMod* nebula_mod_get_instance();

/* Luma imports — macro LUMA_SERVICE genera la tabla de servicios */
#define LUMA_SERVICE(slot, name, major_minor) \
    { 0, 0, name, major_minor, &slot, 0, 0, 0 }

/* LumaPlayerService — obtenido via LUMA_SERVICE */
typedef struct LumaServiceTable {
    int32_t (*get_version)(void);
} LumaServiceTable;

typedef struct LumaPlayerService {
    LumaServiceTable base;
    int32_t (*make)(const LumaMod* mod, const void* init, LumaActor* out);
    int32_t (*remove)(const LumaMod* mod, LumaActor player);
    int32_t (*set_drawn)(const LumaMod* mod, LumaActor player, uint32_t parts);
} LumaPlayerService;

static LumaPlayerService* g_player_service = nullptr;

/* Macro para obtener un servicio Nebula */
#define LUMA_PLAYER_DRAWN_ALL 0xFFFFFFFF

} /* extern "C" */

/* ── Callback NEBULA_MOD_EVENT_FRAME ──────────────────────────── */

static void on_frame(const void* data, void* user) {
    (void)data;
    (void)user;

    if (!starlight::net::starlight_net_is_ready()) return;

    /* 1. Actualizar estado local del jugador (posición, rotación, acción). */
    /*    Nebula provee estos datos a través del servicio de jugador. */

    /* 2. Enviar estado por red. */
    starlight::net::starlight_net_frame();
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

    /* Obtener servicio de jugador */
    LumaPlayerService* player_svc = nullptr;
    /*
     * LUMA_SERVICE(player_service, "player", "1.1") se resuelve
     * en la tabla de imports de Nebula. Aquí se obtiene manualmente.
     */
    (void)mod;
    /* player_svc = g_player_service; */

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
