#pragma once

/**
 * starlight_transport.hpp — Abstracción UDP (Winsock2) no bloqueante.
 *
 * No usa select(): se vacía con recvfrom() hasta WSAEWOULDBLOCK.
 */

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstdint>

namespace starlight::net {

/**
 * monotonic_ms() — Tiempo monotónico en milisegundos usando QPC.
 *
 * Usa QueryPerformanceCounter / QueryPerformanceFrequency para
 * obtener un contador de alta resolución y lo convierte a ms.
 * El primer llamado inicializa el divisor de frecuencia.
 */
static inline uint32_t monotonic_ms() {
    static BOOL  initialized = FALSE;
    static LARGE_INTEGER freq;

    if (!initialized) {
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
            initialized = TRUE;
        } else {
            // Fallback a GetTickCount si QPC no está disponible.
            return static_cast<uint32_t>(GetTickCount());
        }
    }

    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return static_cast<uint32_t>((counter.QuadPart * 1000) / freq.QuadPart);
}

/**
 * transport_send_to() — Envía datos a una dirección destino específica.
 * Útil para respuestas a paquetes entrantes (ej. JOIN_ACK).
 */
int transport_send_to(const uint8_t* data, int length, const sockaddr_in& to);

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
