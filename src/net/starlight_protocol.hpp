#pragma once

/**
 * starlight_protocol.hpp — Definiciones y serialización de paquetes.
 *
 * PKT_JOIN, PKT_JOIN_ACK, PKT_PLAYER_STATE, PKT_KEEP_ALIVE.
 */

#include <winsock2.h>
#include <cstdint>

namespace starlight::net {

enum class PacketType : uint8_t {
    JOIN         = 0x01,
    JOIN_ACK     = 0x02,
    PLAYER_STATE = 0x10,
    KEEP_ALIVE   = 0x20,
};

#pragma pack(push, 1)
struct PacketJoin {
    PacketType type   = PacketType::JOIN;
    uint8_t    player_id;
    uint8_t    name_len;
    char       name[32];
};

struct PacketJoinAck {
    PacketType type     = PacketType::JOIN_ACK;
    uint8_t    player_id;
    uint8_t    player_count;
    uint8_t    reserved;
};

struct PacketPlayerState {
    PacketType type       = PacketType::PLAYER_STATE;
    uint8_t    player_id;
    uint8_t    reserved;
    int16_t    pad[2];
    float      pos_x, pos_y, pos_z;
    float      rot_pitch, rot_yaw, rot_roll;
    int32_t    action;
    int32_t    flags;
};

struct PacketKeepAlive {
    PacketType type   = PacketType::KEEP_ALIVE;
    uint8_t    player_id;
    uint8_t    reserved[3];
};
#pragma pack(pop)

using PacketHandler = void (*)(const uint8_t* data, int length, const sockaddr_in& from);

void protocol_dispatch(const uint8_t* data, int length,
                       const sockaddr_in& from, PacketHandler handler);
int protocol_serialize_player_state(const PacketPlayerState* pkt,
                                    uint8_t* out, int out_size);

} // namespace starlight::net
