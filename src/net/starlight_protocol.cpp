#include "starlight_protocol.hpp"
#include <cstring>

namespace starlight::net {

void protocol_dispatch(const uint8_t* data, int length,
                       const sockaddr_in& from, PacketHandler handler) {
    if (!data || !handler || length < 1) return;

    PacketType type = static_cast<PacketType>(data[0]);

    // Validar longitud mínima según tipo.
    switch (type) {
        case PacketType::JOIN:
            if (length < static_cast<int>(sizeof(PacketJoin))) return;
            break;
        case PacketType::JOIN_ACK:
            if (length < static_cast<int>(sizeof(PacketJoinAck))) return;
            break;
        case PacketType::PLAYER_STATE:
            if (length < static_cast<int>(sizeof(PacketPlayerState))) return;
            break;
        case PacketType::KEEP_ALIVE:
            if (length < static_cast<int>(sizeof(PacketKeepAlive))) return;
            break;
        default:
            return; // Tipo desconocido, descartar.
    }

    handler(data, length, from);
}

int protocol_serialize_player_state(const PacketPlayerState* pkt,
                                    uint8_t* out, int out_size) {
    if (!out || out_size < static_cast<int>(sizeof(PacketPlayerState))) return -1;

    if (pkt) {
        memcpy(out, pkt, sizeof(PacketPlayerState));
    } else {
        // Crear paquete vacío con tipo PLAYER_STATE.
        PacketPlayerState empty{};
        empty.type = PacketType::PLAYER_STATE;
        memcpy(out, &empty, sizeof(PacketPlayerState));
    }

    return static_cast<int>(sizeof(PacketPlayerState));
}

} // namespace starlight::net
