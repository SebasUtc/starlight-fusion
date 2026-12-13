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
 *
 * ── Enlace sin dependencias externas ──
 * NebulaModApi* se obtiene dinámicamente por GetModuleHandleA / GetProcAddress
 * llamando a "nebula_game_mod_api" en nebula.dll.
 * MarioAccess_getPlayerActor se resuelve igual (fallback nullptr).
 * LumaMod* se almacena en nebula_mod_init_wrapper y se retorna desde
 * nebula_mod_get_instance().
 */

#include "net/starlight_net.hpp"
#include "net/starlight_player.hpp"
#include "net/starlight_protocol.hpp"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <windows.h>
#include <winsock2.h>
#include <stdint.h>
#include "nebula_mod_api.h"
#include "luma.h"
#include "luma_player.h"

// ── Macros de exportación MSVC para DLL ──────────────────────────

#ifndef LUMA_EXPORT
#define LUMA_EXPORT __declspec(dllexport)
#endif

/*
 * MarioActor / LiveActor — definición mínima para inyección de estado.
 *
 * MarioActor hereda de LiveActor. Los campos de posición y rotación
 * están en LiveActor, usando starlight::net::Vec3f definido en
 * starlight_player.hpp (incluido arriba via starlight_net.hpp).
 */
class LiveActor {
public:
    starlight::net::Vec3f mPosition;
    starlight::net::Vec3f mRotation;
};

class MarioActor : public LiveActor {
    /* campos adicionales no usados aquí — no son necesarios para sync de posición/rot */
};

// ── Nebula API — resolución dinámica (sin .lib externa) ──────────

/*
 * NebulaModApi — tabla de funciones provista por el host Nebula.
 * Se obtiene dinámicamente en init_nebula_api() vía:
 *   GetModuleHandleA("nebula") → nebula_game_mod_api() → NebulaModApi*
 *
 * La definición completa se obtiene de nebula_mod_api.h incluido arriba.
 */

static const NebulaModApi* g_nebula_api = nullptr;

static void init_nebula_api(void) {
    if (g_nebula_api) return;

    HMODULE hNebula = GetModuleHandleA("nebula");
    if (!hNebula) return;

    typedef const NebulaModApi* (*ApiFunc)(void);
    ApiFunc fn = (ApiFunc)GetProcAddress(hNebula, "nebula_game_mod_api");
    if (fn) {
        g_nebula_api = fn();
    }
}

/*
 * nebula_mod_subscribe — envuelve NebulaModApi::subscribe.
 * Devuelve -1 si la API no está disponible (no suscribe).
 */
static int32_t nebula_mod_subscribe(int32_t event, void* callback, void* user) {
    (void)event;
    (void)callback;
    (void)user;
    if (!g_nebula_api || !g_nebula_api->subscribe) return -1;
    return g_nebula_api->subscribe((NebulaModEvent)event,
                                   (NebulaModCallback)callback, user);
}

/*
 * nebula_mod_get_instance — retorna el LumaMod* pasado a
 * nebula_mod_init_wrapper.
 */
static const LumaMod* g_luma_mod_instance = nullptr;

static const LumaMod* nebula_mod_get_instance(void) {
    return g_luma_mod_instance;
}

/*
 * MarioAccess_getPlayerActor — resuelve el símbolo dinámicamente.
 * Se busca en la imagen del proceso (Nebula / smg_game).
 * Devuelve nullptr si no se encuentra (fallback seguro).
 */
extern "C" MarioActor* MarioAccess_getPlayerActor(void) {
    typedef MarioActor* (*GetPlayerActorFn)(void);
    /* Probar nombres comunes del símbolo en MSVC */
    static GetPlayerActorFn fn = nullptr;
    if (!fn) {
        HMODULE hMod = GetModuleHandleA(nullptr); /* imagen base del proceso */
        if (hMod) {
            fn = (GetPlayerActorFn)GetProcAddress(hMod, "?getPlayerActor@MarioAccess@@YAPAVMarioActor@@XZ");
        }
        /* Mangling Itanium (clang++ / MinGW — smg_game.dll compilado con clang) */
        if (!fn) {
            fn = (GetPlayerActorFn)GetProcAddress(hMod, "_ZN11MarioAccess14getPlayerActorEv");
        }
        /* Nombre C sin decorar */
        if (!fn) {
            fn = (GetPlayerActorFn)GetProcAddress(hMod, "MarioAccess_getPlayerActor");
        }
        /* Si aún no se encontró, probar en nebula.dll */
        if (!fn) {
            HMODULE hNebula = GetModuleHandleA("nebula");
            if (hNebula) {
                fn = (GetPlayerActorFn)GetProcAddress(hNebula, "?getPlayerActor@MarioAccess@@YAPAVMarioActor@@XZ");
            }
        }
        /* Itanium mangling en nebula.dll también */
        if (!fn) {
            HMODULE hNebula = GetModuleHandleA("nebula");
            if (hNebula) {
                fn = (GetPlayerActorFn)GetProcAddress(hNebula, "_ZN11MarioAccess14getPlayerActorEv");
            }
        }
        /* Finalmente, probar en smg_game.dll con todos los nombres */
        if (!fn) {
            HMODULE hGame = GetModuleHandleA("smg_game.dll");
            if (!hGame) hGame = GetModuleHandleA("smg_game");
            if (hGame) {
                fn = (GetPlayerActorFn)GetProcAddress(hGame, "?getPlayerActor@MarioAccess@@YAPAVMarioActor@@XZ");
                if (!fn) fn = (GetPlayerActorFn)GetProcAddress(hGame, "_ZN11MarioAccess14getPlayerActorEv");
                if (!fn) fn = (GetPlayerActorFn)GetProcAddress(hGame, "MarioAccess_getPlayerActor");
            }
        }
    }
    if (!fn) return nullptr;
    return fn();
}

// ── Servicio de jugadores (slot LumaCore) ───────────────────────

/*
 * Slot del servicio de jugadores.
 * LUMA_SERVICE vincula este símbolo a la tabla de imports de Nebula.
 */
static LumaPlayerService g_player_service = {
    { 0 },
    nullptr, nullptr, nullptr
};

// ── Callback NEBULA_MOD_EVENT_FRAME ──────────────────────────────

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
            init.input = LUMA_PLAYER_INPUT_NONE; /* controlado por red */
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

// ── Utilidades de argumentos ─────────────────────────────────────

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

// ── Inicialización del mod (extern "C" para enlazado con Nebula) ─

extern "C" {

/**
 * Nebula llama a esta función al cargar el mod.
 * Se usa para registrar servicios, hooks y callbacks.
 *
 * @param mod Puntero LumaMod provisto por el host Nebula.
 * @return 0 en éxito, -1 en error.
 */
LUMA_EXPORT int32_t nebula_mod_init_wrapper(const LumaMod* mod) {
    (void)mod;

    if (g_luma_mod_instance) return 0;

    /* Guardar instancia LumaMod para nebula_mod_get_instance() */
    g_luma_mod_instance = mod;

    /* Obtener NebulaModApi dinámicamente */
    init_nebula_api();

    /* Leer argumentos de línea de comandos (MSVC __argc / __argv) */
    extern int __argc;
    extern char** __argv;

    bool host_mode = false;
    uint16_t port = 0;
    char remote_ip[64] = {};

    if (!parse_args(__argc, __argv, &host_mode, &port, remote_ip, sizeof(remote_ip))) {
        /* Sin argumentos: modo host por defecto en puerto 9000 */
        host_mode = true;
        port = 9000;
    }

    /* Inicializar módulo de red */
    if (!starlight::net::starlight_net_init(host_mode, port, remote_ip)) {
        ::fprintf(stderr, "[Starlight] Error al inicializar red.\n");
        return -1;
    }

    /* Suscribirse al evento de frame */
    nebula_mod_subscribe(NEBULA_MOD_EVENT_FRAME, (void*)on_frame, nullptr);
    /*
     * NEBULA_MOD_EVENT_FRAME = 0 (primer evento en la enumeración).
     * El callback se ejecutará cada frame, antes del renderizado.
     */

    return 0;
}

} /* extern "C" */
