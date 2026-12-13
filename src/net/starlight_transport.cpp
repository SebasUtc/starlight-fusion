#include "starlight_transport.hpp"
#include <iostream>

namespace starlight::net {

static SOCKET g_socket = INVALID_SOCKET;
static TransportConfig g_config;
static bool g_init = false;

bool transport_init(TransportConfig& config) {
    if (g_init) return true;
    g_config = config;

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        ::fprintf(stderr, "[Starlight] WSAStartup failed.\n");
        return false;
    }

    g_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_socket == INVALID_SOCKET) {
        ::fprintf(stderr, "[Starlight] socket() failed: %lu\n", WSAGetLastError());
        WSACleanup();
        return false;
    }

    u_long non_blocking = 1;
    if (ioctlsocket(g_socket, FIONBIO, &non_blocking) != NO_ERROR) {
        ::fprintf(stderr, "[Starlight] ioctlsocket(FIONBIO) failed.\n");
        closesocket(g_socket);
        WSACleanup();
        return false;
    }

    int optval = 1;
    setsockopt(g_socket, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&optval), sizeof(optval));

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(g_config.port);
    local.sin_addr.s_addr = INADDR_ANY;

    if (bind(g_socket, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR) {
        ::fprintf(stderr, "[Starlight] bind() failed: %lu\n", WSAGetLastError());
        closesocket(g_socket);
        WSACleanup();
        return false;
    }

    g_init = true;
    ::printf("[Starlight] Transporte UDP listo en puerto %u.\n", g_config.port);
    return true;
}

void transport_cleanup() {
    if (!g_init) return;
    if (g_socket != INVALID_SOCKET) {
        closesocket(g_socket);
        g_socket = INVALID_SOCKET;
    }
    WSACleanup();
    g_init = false;
}

int transport_send(const uint8_t* data, int length) {
    if (!g_init || g_socket == INVALID_SOCKET || !data || length <= 0) return -1;

    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(g_config.remote_port);
    inet_pton(AF_INET, g_config.remote_ip, &remote.sin_addr);

    int sent = sendto(g_socket,
                      reinterpret_cast<const char*>(data), length, 0,
                      reinterpret_cast<const sockaddr*>(&remote), sizeof(remote));
    if (sent == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) {
            ::fprintf(stderr, "[Starlight] sendto() error: %d\n", err);
        }
    }
    return sent;
}

void transport_recv(ReceiveCallback callback) {
    if (!g_init || g_socket == INVALID_SOCKET || !callback) return;

    uint8_t buf[1500]; // MTU típico.
    sockaddr_in from{};
    int from_len = sizeof(from);

    // Vaciar el socket hasta que no queden paquetes.
    while (true) {
        int n = recvfrom(g_socket,
                         reinterpret_cast<char*>(buf), sizeof(buf), 0,
                         reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK || err == WSAEWOULDBLOCK) {
                break; // Sin más datos.
            }
            break;
        }
        callback(buf, n, from);
    }
}

int transport_send_to(const uint8_t* data, int length, const sockaddr_in& to) {
    if (!g_init || g_socket == INVALID_SOCKET || !data || length <= 0) return -1;

    int sent = sendto(g_socket,
                      reinterpret_cast<const char*>(data), length, 0,
                      reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    if (sent == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) {
            ::fprintf(stderr, "[Starlight] sendto() error: %d\n", err);
        }
    }
    return sent;
}

SOCKET transport_get_socket() { return g_socket; }
const TransportConfig& transport_get_config() { return g_config; }

} // namespace starlight::net
