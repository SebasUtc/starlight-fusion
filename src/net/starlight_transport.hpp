#pragma once

/**
 * starlight_transport.hpp — Abstracción UDP (Winsock2) no bloqueante.
 *
 * No usa select(): se vacía con recvfrom() hasta WSAEWOULDBLOCK.
 */

#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstdint>

namespace starlight::net {

struct TransportConfig {
    uint16_t port = 7777;
    uint16_t remote_port = 7777;
    char     remote_ip[64] = "127.0.0.1";
    uint32_t max_peers = 4;
    bool     is_host = false;
};

bool transport_init(TransportConfig& config);
void transport_cleanup();
int transport_send(const uint8_t* data, int length);
using ReceiveCallback = void (*)(const uint8_t* data, int length, const sockaddr_in& from);
void transport_recv(ReceiveCallback callback);
SOCKET transport_get_socket();
const TransportConfig& transport_get_config();

} // namespace starlight::net
