#include "starlight_net.hpp"
#include "starlight_transport.hpp"
#include "starlight_protocol.hpp"
#include "starlight_player.hpp"

#include <cstdio>
#include <cstring>

namespace starlight::net {

static bool g_ready = false;
static bool g_host_mode = false;

// ── Handlers de paquetes ───────────────────────────────────────────

static void on_join_packet(const uint8_t* data, int /*length*/, const sockaddr_in& /*from*/) {
    const auto* pkt = reinterpret_cast<const PacketJoin*>(data);
    if (g_host_mode) {
        // Servidor: asignar ID y enviar ACK.
        PacketJoinAck ack{};
        ack.type = PacketType::JOIN_ACK;
        ack.player_count = 1;
        // Buscar ID libre.
        for (int i = 1; i < 4; ++i) {
            auto* p = player_get(static_cast<uint8_t>(i));
            if (p && !p->active) {
                ack.player_id = static_cast<uint8_t>(i);
                player_update_remote_join(ack.player_id, pkt->name);
                break;
            }
        }
        // Enviar ACK al remitente.
        uint8_t buf[sizeof(PacketJoinAck)] = {};
        protocol_serialize_player_state(nullptr, buf, 0); // placeholder
        // (Se implementa envío real en la versión completa)
        (void)buf;
    }
}

static void on_player_state_packet(const uint8_t* data, int /*length*/, const sockaddr_in& from) {
    const auto* pkt = reinterpret_cast<const PacketPlayerState*>(data);
    if (pkt->player_id == 0) return; // propio estado, ignorar.
    player_update_remote(pkt);
    // Guardar peer info.
    auto* p = player_get(pkt->player_id);
    if (p) p->peer = from;
}

static void on_keep_alive(const uint8_t* /*data*/, int /*length*/, const sockaddr_in& /*from*/) {
    // Keep-alive: actualizar timestamp en versión completa.
}

static PacketHandler get_handler(PacketType type) {
    switch (type) {
        case PacketType::JOIN:         return on_join_packet;
        case PacketType::PLAYER_STATE: return on_player_state_packet;
        case PacketType::KEEP_ALIVE:   return on_keep_alive;
        default: return nullptr;
    }
}

// ── Frame callback ─────────────────────────────────────────────────

void starlight_net_frame() {
    if (!g_ready) return;

    // 1. Recibir y deserializar paquetes.
    transport_recv([](const uint8_t* data, int length, const sockaddr_in& from) {
        PacketType type = static_cast<PacketType>(data[0]);
        auto handler = get_handler(type);
        if (handler) {
            handler(data, length, from);
        }
    });

    // 2. Marcar jugadores inactivos.
    player_mark_inactive();

    // 3. Enviar estado local (20-30 Hz).
    static uint32_t last_send = 0;
    static uint32_t tick = 0;
    uint32_t now = 0;
    // Usar un contador simple para ~25 Hz (cada 4 frames a 100fps).
    if (tick++ % 4 == 0) {
        Vec3f pos, rot;
        player_get_local_pos(pos);
        player_get_local_rot(rot);

        PacketPlayerState pkt{};
        pkt.type = PacketType::PLAYER_STATE;
        pkt.player_id = 0;
        pkt.pos_x = pos.x; pkt.pos_y = pos.y; pkt.pos_z = pos.z;
        pkt.rot_pitch = rot.x; pkt.rot_yaw = rot.y; pkt.rot_roll = rot.z;
        player_get_local_pos(pos); // action/flags se obtienen de Nebula.

        uint8_t buf[sizeof(PacketPlayerState)] = {};
        int sent = protocol_serialize_player_state(&pkt, buf, sizeof(buf));
        if (sent > 0) {
            transport_send(buf, sent);
        }
    }
}

// ── API pública ────────────────────────────────────────────────────

bool starlight_net_init(bool host_mode, uint16_t port, const char* remote_ip) {
    if (g_ready) return true;

    g_host_mode = host_mode;

    TransportConfig cfg{};
    cfg.port = port;
    cfg.remote_port = port;
    cfg.is_host = host_mode;
    if (remote_ip) std::snprintf(cfg.remote_ip, sizeof(cfg.remote_ip), "%s", remote_ip);

    if (!transport_init(cfg)) {
        ::fprintf(stderr, "[Starlight] Fallo al inicializar transporte.\n");
        return false;
    }

    InterpolationConfig interp{};
    player_init(interp);

    g_ready = true;
    ::printf("[Starlight] Red lista. Modo: %s, Puerto: %u\n",
             host_mode ? "HOST" : "CLIENT", port);
    return true;
}

void starlight_net_cleanup() {
    if (!g_ready) return;
    player_cleanup();
    transport_cleanup();
    g_ready = false;
    ::printf("[Starlight] Red cerrada.\n");
}

bool starlight_net_is_ready() { return g_ready; }
bool starlight_net_is_host() { return g_host_mode; }

} // namespace starlight::net
