/**
 * starlight_net.cpp — Capa de red Starlight Fusion.
 *
 * Se integra con LumaCore via LUMA_SERVICE(LumaNetLocalService):
 *   - udp_open(mod, port, local_network, fn, user, &out)
 *   - send_to(mod, socket, host, port, data, bytes)
 *   - take_datagram(mod, socket, buf, size, &from)
 *   - close(mod, handle)
 *
 * Flujo del cliente (is_host == false):
 *   1. starlight_net_init() → udp_open con port=0 (efímero).
 *   2. Cada frame, si aún no se recibió JOIN_ACK, enviar PacketJoin
 *      al remote_ip:port cada ~500 ms.
 *   3. Al recibir PacketJoinAck, guardar player_id asignado.
 *   4. A partir de ahí, enviar PacketPlayerState con ese player_id
 *      cada ~40 ms (25 Hz).
 *
 * Flujo del servidor (is_host == true):
 *   1. starlight_net_init() → udp_open con el puerto especificado.
 *   2. s_local_player_id se mantiene en 0 siempre (es el host).
 *   3. Al recibir PacketJoin de un peer, asignar ID 1..3 y enviar
 *      PacketJoinAck con el ID asignado al peer remitente.
 *   4. send_local_state envía estado a todos los peers conectados
 *      (s_peers[1..3] donde port != 0).
 */

#include "net/starlight_net.hpp"
#include "net/starlight_protocol.hpp"
#include "net/starlight_player.hpp"

namespace starlight::net {

// ── Servicio y módulo (inyectados por starlight_main.cpp) ─────

static const LumaMod* s_mod = nullptr;
static const LumaCore* s_core = nullptr;
static const LumaNetLocalService* s_net_service = nullptr;

// ── Estado interno ──────────────────────────────────────────────

static bool s_ready = false;
static bool s_is_host = false;
static LumaHandle s_socket = 0;
[[maybe_unused]] static uint16_t s_port = 9000;
/* Buffer persistente para la IP remota (copiado en starlight_net_init).
   Evita dangling-pointer: remote_ip viene de s_mods_service->option()
   que devuelve puntero a buffer interno del juego que puede invalidarse. */
static char s_remote_host_buf[48] = "127.0.0.1";
/* Puntero a s_remote_host_buf (siempre válido, vive en .data/.bss). */
static const char* s_remote_host_literal = "127.0.0.1";

// ── Estado de unión (client-side join handshake) ────────────────

static bool s_joined = false;
static uint8_t s_local_player_id = 0;
/* ID local bajo el cual el cliente representa al host (el host usa ID 0
 * en el cable; el cliente lo remapea a un ID que no colisione con el suyo,
 * típicamente 1 → host=2). Se calcula al recibir JOIN_ACK. */
static uint8_t s_host_remote_id = 0;
[[maybe_unused]] static uint64_t s_last_join_send = 0;
static uint64_t s_last_state_send = 0;
static char s_player_name[32] = "Player";

// ── Estado del servidor (host mode) ─────────────────────────────
/*
 * peers[i] almacena el LumaNetPeer de cada jugador remoto (i = 1..3).
 * peer_index[id] = índice en peers[].
 */
static struct LumaNetPeer s_peers[4];  // [0] = host mismo, [1..3] = remotos
static uint8_t s_peer_index[8] = {0};

// ── Helpers de diagnóstico ───────────────────────────────────────

/* Append decimal int at *p (bounded by end). Handles negatives. */
static char* diag_append_int(char* p, char* end, int32_t v) {
    if (v < 0) { if (p < end) *p++ = '-'; v = -v; }
    char tmp[12]; int t = 0;
    if (v == 0) { tmp[t++] = '0'; }
    while (v > 0 && t < 12) { tmp[t++] = static_cast<char>('0' + (v % 10)); v /= 10; }
    while (t > 0 && p < end) { *p++ = tmp[--t]; }
    return p;
}

static char* diag_append_str(char* p, char* end, const char* s) {
    while (*s != '\0' && p < end) { *p++ = *s++; }
    return p;
}

// ── Callback de eventos LumaCore ─────────────────────────────────
static void on_net_event(void* user, const LumaEvent* event) {
    (void)user;
    if (event == nullptr) return;
    /* Diagnostic (un solo disparo): kind/status/handle ANTES de cualquier
       filtro. Ojo: el campo se llama `kind` (no `type`);
       LUMA_NET_EVENT_DATAGRAM == 7 (luma_net.h). */
    static bool s_diag_event = false;
    if (!s_diag_event && s_core != nullptr && s_mod != nullptr) {
        s_diag_event = true;
        char msg[112];
        char* p = msg;
        char* end = msg + sizeof(msg) - 1;
        p = diag_append_str(p, end, "[starlight] DIAG on_net_event kind=");
        p = diag_append_int(p, end, static_cast<int32_t>(event->kind));
        p = diag_append_str(p, end, " status=");
        p = diag_append_int(p, end, event->status);
        p = diag_append_str(p, end, " handle=");
        p = diag_append_int(p, end, static_cast<int32_t>(event->handle));
        *p = '\0';
        s_core->log(s_mod, msg);
    }
    if (event->kind != LUMA_NET_EVENT_DATAGRAM) return;

    /* Drenar todos los datagramas pendientes. */
    uint8_t buf[1500];
    LumaNetPeer from;
    while (true) {
        int64_t len = s_net_service != nullptr
            ? s_net_service->take_datagram(s_mod, s_socket, buf, sizeof(buf), &from)
            : -1;

        if (len < 0) break;

        if (len > 0 && s_ready) {
            starlight_net_dispatch(buf, static_cast<int>(len), &from);
        }
    }
}

// ── Helpers de red ──────────────────────────────────────────────

__attribute__((unused)) static int net_send_to(const uint8_t* data, int length,
                       const char* host, uint16_t port) {
    if (!s_ready || s_net_service == nullptr || s_socket == 0)
        return -1;
    return s_net_service->send_to(s_mod, s_socket, host, port, data, static_cast<uint64_t>(length));
}

/* Copiar string manualmente. */
static void str_copy(char* dst, const char* src, int max_len) {
    int i = 0;
    while (src[i] != '\0' && i < max_len - 1) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

/* Copiar bytes manualmente (cero memcpy). */
static void copy_bytes(uint8_t* dst, const uint8_t* src, int n) {
    for (int i = 0; i < n; ++i) {
        dst[i] = src[i];
    }
}

// ── Inicialización / limpieza ───────────────────────────────────

bool starlight_net_init(const LumaMod* mod, const LumaCore* core,
                        const LumaNetLocalService* net_svc,
                        bool is_host, uint16_t port, const char* remote_ip) {
    s_mod = mod;
    s_core = core;
    s_net_service = net_svc;
    s_is_host = is_host;
    s_port = port;
    s_joined = false;
    s_local_player_id = 0;
    s_last_join_send = 0;
    s_last_state_send = 0;

    /* Limpiar tabla de peers del servidor. */
    for (int i = 0; i < 4; ++i) {
        s_peers[i].host[0] = '\0';
        s_peers[i].port = 0;
    }
    for (int i = 0; i < 8; ++i) {
        s_peer_index[i] = 0;
    }

    /* Copiar IP remota en buffer persistente (evita dangling-pointer
       de remote_ip que proviene de s_mods_service->option()). */
    if (remote_ip != nullptr && remote_ip[0] != '\0') {
        str_copy(s_remote_host_buf, remote_ip, 48);
        s_remote_host_literal = s_remote_host_buf;
    }

    /*
     * Abrir socket UDP con LumaCore.
     * Host: usa el puerto especificado.
     * Cliente: usa 0 (puerto efímero) para no chocar con el host.
     */
    uint16_t open_port = is_host ? port : 0;

    if (net_svc != nullptr) {
        LumaHandle handle = 0;
        int32_t result = net_svc->udp_open(mod, open_port, 1u,
                                            on_net_event, nullptr, &handle);
        s_ready = (result == 0 && handle != 0);
        s_socket = handle;

        /* ── Diagnóstico: UDP socket open ──────────────────── */
        if (core->log != nullptr) {
            if (s_ready) {
                char msg[80]; int p = 0;
                const char* ok = "[starlight] udp open OK socket=";
                while (*ok != '\0' && p < 72) { msg[p++] = *ok++; }
                // print handle as hex-like digits
                LumaHandle h = handle;
                if (h == 0) { msg[p++] = '0'; }
                else {
                    char tmp[16]; int t = 0;
                    while (h > 0 && t < 15) {
                        int d = h % 10; h /= 10;
                        tmp[t++] = (char)('0' + d);
                    }
                    while (t > 0 && p < 79) { msg[p++] = tmp[--t]; }
                }
                msg[p] = '\0';
                core->log(mod, msg);
            } else {
                char msg[80]; int p = 0;
                const char* fail = "[starlight] udp open FAIL result=";
                while (*fail != '\0' && p < 72) { msg[p++] = *fail++; }
                char tmp[16]; int t = 0;
                int r = result;
                if (r == 0) { msg[p++] = '0'; }
                else {
                    int sign = 1;
                    if (r < 0) { sign = -1; r = -r; }
                    while (r > 0 && t < 15) { tmp[t++] = (char)('0' + (r % 10)); r /= 10; }
                    if (sign < 0 && p < 79) msg[p++] = '-';
                    while (t > 0 && p < 79) { msg[p++] = tmp[--t]; }
                }
                msg[p] = '\0';
                core->log(mod, msg);
            }
        }
    } else {
        s_ready = false;

        /* ── Diagnóstico: net_svc == nullptr ───────────────── */
        if (core->log != nullptr) {
            core->log(mod, "[starlight] net_svc is nullptr");
        }
    }

    if (s_ready && s_is_host) {
        /* Host: el jugador local SIEMPRE es ID 0 (nunca se cambia). */
        s_local_player_id = 0;
        s_joined = true;
    }

    return s_ready;
}

void starlight_net_cleanup(const LumaMod* mod,
                            const LumaNetLocalService* net_svc) {
    (void)mod;
    if (s_ready && net_svc != nullptr && s_socket != 0) {
        net_svc->close(mod, s_socket);
    }
    s_ready = false;
    s_socket = 0;
    s_joined = false;
    s_local_player_id = 0;
    s_host_remote_id = 0;
}

// ── Servidor: asignar slot libre a nuevo jugador ────────────────

static uint8_t host_assign_slot(const struct LumaNetPeer* peer) {
    for (uint8_t id = 1; id <= 3; ++id) {
        if (s_peer_index[id] == 0) {
            int idx = 0;
            for (int i = 1; i < 4; ++i) {
                if (s_peers[i].host[0] == '\0') {
                    idx = i;
                    break;
                }
            }
            s_peers[idx] = *peer;
            s_peer_index[id] = static_cast<uint8_t>(idx);
            return id;
        }
    }
    return 0;
}

/* Buscar ID de jugador cuyo peer coincida con 'peer'. */
static uint8_t host_find_player_by_peer(const struct LumaNetPeer* peer) {
    for (uint8_t id = 1; id <= 3; ++id) {
        if (s_peer_index[id] > 0 && s_peers[s_peer_index[id]].port == peer->port) {
            int hi = 0;
            while (peer->host[hi] != '\0') {
                if (s_peers[s_peer_index[id]].host[hi] != peer->host[hi]) break;
                ++hi;
            }
            if (peer->host[hi] == '\0') return id;
        }
    }
    return 0;
}

/* Remover jugador del servidor cuando se desconecta. */
static void host_remove_player(uint8_t id) {
    if (id < 1 || id > 3) return;
    uint8_t idx = s_peer_index[id];
    if (idx > 0) {
        s_peers[idx].host[0] = '\0';
        s_peers[idx].port = 0;
        s_peer_index[id] = 0;
    }
    player_mark_remote_inactive(id);
}

// ── Envío de estado del jugador local ───────────────────────────

static void send_local_state(const LumaMod* mod,
                             const LumaNetLocalService* net_svc) {
    if (!s_ready || !s_joined || s_net_service == nullptr || s_socket == 0) return;

    /* Construir paquete PLAYER_STATE. */
    PacketPlayerState pkt;
    pkt.type = PacketType::PLAYER_STATE;
    pkt.player_id = static_cast<uint8_t>(s_local_player_id);
    /* hip_drop/wall_jump/squat (antes reserved[3]): se rellenan desde
     * PlayerData más abajo; aquí solo el valor por defecto. */
    pkt.hip_drop = 0;
    pkt.wall_jump = 0;
    pkt.squat = 0;

    Vec3f pos, rot, vel;
    player_get_local_pos(pos);
    player_get_local_rot(rot);
    player_get_local_velocity(vel);

    pkt.pos_x = pos.x;
    pkt.pos_y = pos.y;
    pkt.pos_z = pos.z;
    pkt.rot_pitch = rot.x;
    pkt.rot_yaw = rot.y;
    pkt.rot_roll = rot.z;
    pkt.vel_x = vel.x;
    pkt.vel_y = vel.y;
    pkt.vel_z = vel.z;

    PlayerData* local = player_get(static_cast<uint8_t>(s_local_player_id));
    if (local != nullptr) {
        pkt.action = local->action;
        pkt.flags = local->flags;
        pkt.anim_state = local->anim_state;
        /* Animación directa: copiar nombre BCK, pesos y suelo. */
        copy_bytes(reinterpret_cast<uint8_t*>(pkt.anim_name),
                   reinterpret_cast<const uint8_t*>(local->anim_name), 48);
        for (int i = 0; i < 4; ++i) {
            pkt.anim_weights[i] = local->anim_weights[i];
        }
        pkt.on_ground = local->on_ground;
        /* Refinamiento visual (fase 2): grupo, rate, walk index,
         * orientación 3D y jumping. */
        copy_bytes(reinterpret_cast<uint8_t*>(pkt.group_name),
                   reinterpret_cast<const uint8_t*>(local->group_name), 48);
        pkt.anim_rate = local->anim_rate;
        pkt.anim_frame = local->anim_frame;
        pkt.walk_speed_index = local->walk_speed_index;
        pkt.front_x = local->front_vec.x;
        pkt.front_y = local->front_vec.y;
        pkt.front_z = local->front_vec.z;
        pkt.head_x = local->head_vec.x;
        pkt.head_y = local->head_vec.y;
        pkt.head_z = local->head_vec.z;
        pkt.jump_x = local->jump_vec.x;
        pkt.jump_y = local->jump_vec.y;
        pkt.jump_z = local->jump_vec.z;
        for (int i = 0; i < 9; ++i) {
            pkt.basemtx_rot[i] = local->basemtx_rot[i];
        }
        pkt.jumping = local->jumping;
        /* Evento "me saltaron encima": contador + slot objetivo. */
        pkt.trample_seq = local->trample_seq;
        pkt.trample_target = local->trample_target;
        /* Bits hipDrop/wallJump/squat: ground pound, wall jump y backflip. */
        pkt.hip_drop = local->hip_drop;
        pkt.wall_jump = local->wall_jump;
        pkt.squat = local->squat;
    } else {
        pkt.action = 0;
        pkt.flags = 0;
        pkt.anim_state = 0;
        pkt.anim_name[0] = '\0';
        for (int i = 0; i < 4; ++i) {
            pkt.anim_weights[i] = 0.0f;
        }
        pkt.on_ground = 1;
        pkt.group_name[0] = '\0';
        pkt.anim_rate = 1.0f;
        pkt.anim_frame = 0.0f;
        pkt.walk_speed_index = 0;
        pkt.front_x = 0.0f;
        pkt.front_y = 0.0f;
        pkt.front_z = 0.0f;
        pkt.head_x = 0.0f;
        pkt.head_y = 0.0f;
        pkt.head_z = 0.0f;
        pkt.jump_x = 0.0f;
        pkt.jump_y = 0.0f;
        pkt.jump_z = 0.0f;
        for (int i = 0; i < 9; ++i) {
            pkt.basemtx_rot[i] = 0.0f;
        }
        pkt.jumping = 0;
        pkt.trample_seq = 0;
        pkt.trample_target = 0;
        pkt.hip_drop = 0;
        pkt.wall_jump = 0;
        pkt.squat = 0;
    }

    uint8_t buffer[PACKET_MAX_SIZE];
    int len = static_cast<int>(sizeof(PacketPlayerState));
    copy_bytes(buffer, reinterpret_cast<const uint8_t*>(&pkt), len);

    if (s_is_host) {
        /* Host: enviar a todos los peers conectados [1..3]. */
        for (int i = 1; i < 4; ++i) {
            if (s_peers[i].port != 0) {
                net_svc->send_to(mod, s_socket, s_peers[i].host, s_peers[i].port,
                             buffer, static_cast<uint64_t>(len));
            }
        }
    } else {
        /* Cliente: enviar al host (la ruta ya quedó probada por JOIN/JOIN_ACK). */
        net_svc->send_to(mod, s_socket, s_remote_host_literal, s_port,
                     buffer, static_cast<uint64_t>(len));
    }
}

// ── Envío de join (cliente) ─────────────────────────────────────

static void send_join_request(const LumaMod* mod,
                              const LumaNetLocalService* net_svc,
                              uint64_t now_ms) {
    if (s_joined || !s_ready || s_net_service == nullptr || s_socket == 0) return;

    /* DIAG: join check */
    if (s_core && mod) {
        static int c = 0;
        if (++c == 1) s_core->log(mod, "[starlight] DIAG send_join_request reached");
    }

    /* Rate limit: enviar JOIN cada ~500 ms máximo. La primera vez
     * (s_last_join_send == 0) se envía de inmediato: con now_ms=0 el
     * elapsed era pequeño y el JOIN nunca salía. */
    uint64_t elapsed = now_ms - s_last_join_send;
    if (s_last_join_send != 0 && elapsed < 500) return;
    s_last_join_send = now_ms;

    /* Construir paquete JOIN. */
    PacketJoin pkt;
    pkt.type = PacketType::JOIN;
    pkt.player_id = 0;
    pkt.reserved = 0;
    pkt.name_len = 0;
    str_copy(pkt.name, s_player_name, 32);
    {
        int i = 0;
        while (pkt.name[i] != '\0') ++i;
        pkt.name_len = static_cast<uint8_t>(i);
    }

    uint8_t buffer[PACKET_MAX_SIZE];
    int len = static_cast<int>(sizeof(PacketJoin));
    copy_bytes(buffer, reinterpret_cast<const uint8_t*>(&pkt), len);

    int32_t send_ret = net_svc->send_to(mod, s_socket, s_remote_host_literal, s_port,
                 buffer, static_cast<uint64_t>(len));

    /* Diagnostic (un solo disparo): resultado de send_to del cliente al
       enviar JOIN. LUMA_OK = 0 → éxito; cualquier otro valor es error. */
    static bool s_diag_send = false;
    if (!s_diag_send && s_core != nullptr && mod != nullptr) {
        s_diag_send = true;
        char msg[128];
        char* p = msg;
        char* end = msg + sizeof(msg) - 1;
        p = diag_append_str(p, end, "[starlight] DIAG send_to JOIN ret=");
        p = diag_append_int(p, end, send_ret);
        p = diag_append_str(p, end, " host=");
        p = diag_append_str(p, end, s_remote_host_literal);
        p = diag_append_str(p, end, " port=");
        p = diag_append_int(p, end, static_cast<int32_t>(s_port));
        *p = '\0';
        s_core->log(mod, msg);
    }
}

// ── Frame principal ─────────────────────────────────────────────

void starlight_net_frame(const LumaMod* mod,
                         const LumaNetLocalService* net_svc,
                         uint64_t now_ms, float dt) {
    if (!s_ready) return;

     /* DIAG: frame called */
    static int s_frame_count = 0;
    if (++s_frame_count == 1) {
        if (s_core && mod) {
            char buf[64]; int p = 0;
            const char* s = "[starlight] DIAG frame_start ish=";
            while (*s && p < 50) buf[p++] = *s++;
            buf[p++] = s_is_host ? '1' : '0';
            buf[p] = '\0';
            s_core->log(mod, buf);
        }
    }
    /* DIAG tick: cada ~5 s prueba que el callback sigue disparándose y el
     * reloj acumulado avanza (los diags one-shot no lo demostraban). */
    static uint64_t s_last_tick_log = 0;
    if (s_last_tick_log == 0 || now_ms - s_last_tick_log >= 5000) {
        s_last_tick_log = now_ms;
        if (s_core != nullptr && mod != nullptr) {
            char buf[96];
            char* p = buf;
            char* end = buf + sizeof(buf) - 1;
            p = diag_append_str(p, end, "[starlight] DIAG tick t=");
            p = diag_append_int(p, end, static_cast<int32_t>(now_ms & 0x7FFFFFFFu));
            p = diag_append_str(p, end, " frames=");
            p = diag_append_int(p, end, s_frame_count);
            *p = '\0';
            s_core->log(mod, buf);
        }
    }
   /* ── Modo Cliente ────────────────────────────────────────── */
    if (!s_is_host) {
        if (!s_joined) {
            send_join_request(mod, net_svc, now_ms);
        }

        if (s_joined && s_local_player_id > 0) {
            /* s_last_state_send == 0 = primera vez: enviar de inmediato. */
            uint64_t elapsed = now_ms - s_last_state_send;
            if (s_last_state_send == 0 || elapsed >= 40) {
                s_last_state_send = now_ms;
                send_local_state(mod, net_svc);
            }
        }
    }

    /* ── Modo Host ───────────────────────────────────────────── */
    if (s_is_host && s_joined) {
        uint64_t elapsed = now_ms - s_last_state_send;
        if (s_last_state_send == 0 || elapsed >= 40) {
            s_last_state_send = now_ms;
            send_local_state(mod, net_svc);
        }
    }

    /* Interpolar jugadores remotos. */
    player_update_interpolation(dt);
}

// ── Estado público ──────────────────────────────────────────────

bool starlight_net_is_ready() { return s_ready; }

/* Forzar el envío inmediato del próximo PLAYER_STATE: se llama cuando el
 * BCK del local cambia (p.ej. arranque de HipDropStart, que dura ~15
 * frames) para no esperar al tick de 40 ms y no perder el inicio de la
 * acción aérea. s_last_state_send = 0 → el próximo frame envía ya. */
void starlight_net_mark_anim_dirty() { s_last_state_send = 0; }
bool starlight_net_is_host() { return s_is_host; }
bool starlight_net_is_connected() { return s_ready && s_joined; }
uint8_t starlight_net_host_remote_id() { return s_host_remote_id; }

// ── Dispatch público ────────────────────────────────────────────

void starlight_net_dispatch(const uint8_t* data, int length,
                            const struct LumaNetPeer* peer) {
    if (data == nullptr || length <= 0 || peer == nullptr) return;
    if (!protocol_validate_header(data, length)) return;

    PacketType type = protocol_parse_type(data, length);

    switch (type) {
        /* ═══════ JOIN — cliente solicitando unión ═══════ */
        case PacketType::JOIN: {
            if (s_is_host) {
                /* Si el peer ya está registrado, ignorar JOIN duplicado. */
                uint8_t existing_id = host_find_player_by_peer(peer);
                if (existing_id > 0) break;

                /* ── Diagnóstico: JOIN recibido ────────────────── */
                if (s_core->log != nullptr) {
                    s_core->log(s_mod, "[starlight] JOIN received from peer");
                }

                uint8_t id = host_assign_slot(peer);
                if (id == 0) break;

                /* Registrar al cliente como jugador remoto ANTES de que
                 * lleguen sus PLAYER_STATE; si no, player_update_remote
                 * no lo encuentra y los datos se descartan en silencio. */
                player_update_remote_join(id, s_player_name);

                /* Host SIEMPRE se mantiene en ID 0.
                 * Solo asigna al cliente entrante y responde ACK. */

                PacketJoinAck ack;
                ack.type = PacketType::JOIN_ACK;
                ack.player_id = id;
                ack.player_count = static_cast<uint8_t>(player_count_active());
                ack.reserved[0] = 0;
                ack.reserved[1] = 0;

                uint8_t buffer[PACKET_MAX_SIZE];
                copy_bytes(buffer,
                           reinterpret_cast<const uint8_t*>(&ack),
                           static_cast<int>(sizeof(PacketJoinAck)));

                if (s_net_service != nullptr && s_socket != 0) {
                    s_net_service->send_to(s_mod, s_socket, peer->host, peer->port,
                     buffer,
                     static_cast<uint64_t>(sizeof(PacketJoinAck)));
                }
            }
            break;
        }

        /* ═══════ JOIN_ACK — servidor confirmando unión ═══════ */
        case PacketType::JOIN_ACK: {
            if (!s_is_host) {
                const PacketJoinAck* ack =
                    reinterpret_cast<const PacketJoinAck*>(data);
                s_local_player_id = ack->player_id;
                s_joined = true;

                /* El host en el cable usa ID 0. Reservarle un ID local que
                 * NO colisione con el propio (s_local_player_id suele ser 1,
                 * así que el host queda como 2). Registrlo ahora como
                 * jugador remoto para que player_update_remote lo encuentre. */
                s_host_remote_id = 0;
                for (uint8_t cand = 1; cand <= 3; ++cand) {
                    if (cand != s_local_player_id) { s_host_remote_id = cand; break; }
                }
                if (s_host_remote_id > 0) {
                    player_update_remote_join(s_host_remote_id, s_player_name);
                }

                /* ── Diagnóstico: JOIN_ACK recibido ────────────── */
                if (s_core->log != nullptr) {
                    char msg[64]; int p = 0;
                    const char* prefix = "[starlight] JOIN_ACK id=";
                    while (*prefix != '\0' && p < 50) { msg[p++] = *prefix++; }
                    uint8_t aid = ack->player_id;
                    if (aid == 0) { msg[p++] = '0'; }
                    else {
                        char tmp[4]; int t = 0;
                        while (aid > 0 && t < 3) { tmp[t++] = (char)('0' + (aid % 10)); aid /= 10; }
                        while (t > 0 && p < 63) { msg[p++] = tmp[--t]; }
                    }
                    msg[p] = '\0';
                    s_core->log(s_mod, msg);
                }
            }
            break;
        }

        /* ═══════ PLAYER_STATE — estado de posición/rotación ═══════ */
        case PacketType::PLAYER_STATE: {
            const PacketPlayerState* pkt =
                protocol_deserialize_player_state(data, length);
            if (pkt == nullptr) break;

            /* ── Diagnóstico: cada PLAYER_STATE recibido ───────── */
            if (s_core->log != nullptr) {
                char msg[120]; int p = 0;
                const char* prefix = "[starlight] PLAYER_STATE id=";
                while (*prefix != '\0' && p < 90) { msg[p++] = *prefix++; }
                uint8_t pid = pkt->player_id;
                if (pid == 0) { msg[p++] = '0'; }
                else {
                    char tmp[4]; int t = 0;
                    while (pid > 0 && t < 3) { tmp[t++] = (char)('0' + (pid % 10)); pid /= 10; }
                    while (t > 0 && p < 115) { msg[p++] = tmp[--t]; }
                }
                msg[p++] = ' ';
                const char* coord = "pos=";
                while (*coord != '\0' && p < 115) { msg[p++] = *coord++; }
                char tmp2[4];
                int t2 = 0;
                uint16_t px = static_cast<uint16_t>(pkt->pos_x);
                if (px == 0) { msg[p++] = '0'; }
                else {
                    while (px > 0 && t2 < 3) { tmp2[t2++] = (char)('0' + (px % 10)); px /= 10; }
                    while (t2 > 0 && p < 118) { msg[p++] = tmp2[--t2]; }
                }
                msg[p] = '\0';
                s_core->log(s_mod, msg);
            }

            uint8_t id = pkt->player_id;
            if (!s_is_host) {
                /* Cliente: el host envía su estado como ID 0 → mapear al
                 * ID local reservado para el host (NO a 1: el propio
                 * cliente suele tener ese ID y los datos pisarían al
                 * jugador local en vez de crear un actor remoto). */
                if (id == 0 && s_host_remote_id > 0) {
                    PacketPlayerState modified = *pkt;
                    modified.player_id = s_host_remote_id;
                    player_update_remote(&modified);
                } else if (id == 0) {
                    /* Aún no hay JOIN_ACK válido: descartar sin pisar nada. */
                } else {
                    player_update_remote(pkt);
                }
            } else {
                /* Host: actualizar jugador remoto identificado. */
                uint8_t found_id = host_find_player_by_peer(peer);
                if (id >= 1 && id <= 3 && found_id == id) {
                    player_update_remote(pkt);
                } else if (s_core->log != nullptr) {
                    /* Logear porqué se descartó el PLAYER_STATE. */
                    char msg[120]; int p = 0;
                    const char* prefix = "[starlight] PLAYER_STATE DROP id=";
                    while (*prefix != '\0' && p < 90) { msg[p++] = *prefix++; }
                    if (id == 0) { msg[p++] = '0'; }
                    else {
                        char tmp[4]; int t = 0;
                        while (id > 0 && t < 3) { tmp[t++] = (char)('0' + (id % 10)); id /= 10; }
                        while (t > 0 && p < 110) { msg[p++] = tmp[--t]; }
                    }
                    msg[p++] = ' ';
                    const char* reason = found_id == 0 ? "peer_mismatch" : "id_range";
                    while (*reason != '\0' && p < 118) { msg[p++] = *reason++; }
                    msg[p] = '\0';
                    s_core->log(s_mod, msg);
                }
            }
            break;
        }

        /* ═══════ KEEP_ALIVE ═══════ */
        case PacketType::KEEP_ALIVE:
            break;

        /* ═══════ DISCONNECT ═══════ */
        case PacketType::DISCONNECT: {
            if (s_is_host) {
                uint8_t id = host_find_player_by_peer(peer);
                if (id > 0) {
                    host_remove_player(id);
                }
            }
            break;
        }

        default:
            break;
    }
}

void starlight_net_peer_lost(const struct LumaNetPeer* peer) {
    (void)peer;
    if (s_is_host && peer != nullptr) {
        uint8_t id = host_find_player_by_peer(peer);
        if (id > 0) {
            host_remove_player(id);
        }
    }
}

} // namespace starlight::net
