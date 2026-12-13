#include "starlight_net.hpp"
#include "starlight_transport.hpp"
#include "starlight_protocol.hpp"
#include "starlight_player.hpp"

#include <cstdio>
#include <cstring>

namespace starlight::net {

static bool g_ready = false;
static bool g_host_mode = false;
static bool g_client_connected = false;

// ── Handlers de paquetes ───────────────────────────────────────────

static void on_join_packet(const uint8_t* data, int /*length*/, const sockaddr_in& from) {
    const auto* pkt = reinterpret_cast<const PacketJoin*>(data);
    if (g_host_mode) {
        // Buscar ID libre (1-3).
        uint8_t assigned_id = 0;
        for (int i = 1; i < 4; ++i) {
            auto* p = player_get(static_cast<uint8_t>(i));
            if (p && !p->active) {
                assigned_id = static_cast<uint8_t>(i);
                break;
            }
        }
        if (assigned_id == 0) return; // Sin slots disponibles.

        // Registrar jugador con nombre y guardar dirección del cliente.
        auto* p = player_get(assigned_id);
        if (p) {
            p->id = assigned_id;
            p->active = true;
            p->peer = from; // Guardar sockaddr_in del cliente remoto.
            if (pkt) {
                ::strncpy(p->name, pkt->name, sizeof(p->name) - 1);
                p->name[sizeof(p->name) - 1] = '\0';
            }
            ::printf("[Starlight] Jugador %s (ID=%u) unido desde %s:%u.\n",
                     p->name, assigned_id,
                     inet_ntoa(from.sin_addr), ntohs(from.sin_port));
        }

        // Enviar PKT_JOIN_ACK al cliente.
        PacketJoinAck ack{};
        ack.type     = PacketType::JOIN_ACK;
        ack.player_id = assigned_id;
        ack.player_count = static_cast<uint8_t>(player_count_active());

        int sent = transport_send_to(reinterpret_cast<const uint8_t*>(&ack),
                                     sizeof(ack), from);
        if (sent > 0) {
            ::printf("[Starlight] JOIN_ACK enviado a %s (slot %u).\n",
                     inet_ntoa(from.sin_addr), assigned_id);
        }
    }
}

static void on_join_ack_packet(const uint8_t* data, int /*length*/, const sockaddr_in& /*from*/) {
    const auto* pkt = reinterpret_cast<const PacketJoinAck*>(data);
    if (!g_host_mode && pkt) {
        // Cliente: conexión establecida.
        g_client_connected = true;
        ::printf("[Starlight] JOIN_ACK recibido — conectado (slot %u, %u jugadores).\n",
                 pkt->player_id, pkt->player_count);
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
        case PacketType::JOIN_ACK:     return on_join_ack_packet;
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

    // 3. Enviar estado local (~25 Hz).
    static uint32_t last_send = 0;
    uint32_t now = monotonic_ms();
    if (now - last_send >= 40) {
        last_send = now;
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
bool starlight_net_is_connected() { return g_client_connected; }

} // namespace starlight::net
