/**
 * starlight_protocol.cpp — Serialización y validación de paquetes.
 *
 * Cero CRT: nada de memcpy, memset, snprintf, std::...
 * Usa solo aritmética de punteros y bucles manuales.
 */

#include "net/starlight_protocol.hpp"

namespace starlight::net {

// ── Helpers manuales (cero CRT) ─────────────────────────────────

/** Copiar N bytes de src a dst sin usar memcpy. */
static inline void copy_bytes(uint8_t* dst, const uint8_t* src, int n) {
    for (int i = 0; i < n; ++i) {
        dst[i] = src[i];
    }
}

/** Comparar si los primeros N bytes de a y b son iguales. */
__attribute__((unused)) static inline bool bytes_equal(const uint8_t* a, const uint8_t* b, int n) {
    for (int i = 0; i < n; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

/** Convertir endianía de host a little-endian para un uint16. */
static inline uint16_t host_to_le16(uint16_t v) {
#if defined(_LITTLE_ENDIAN) || (defined(__LITTLE_ENDIAN__) && __LITTLE_ENDIAN__)
    return v; // ya en little-endian en x86/x64
#else
    return (v >> 8) | (v << 8);
#endif
}

/** Convertir little-endian a host para un uint16. */
__attribute__((unused)) static inline uint16_t le16_to_host(uint16_t v) {
    return host_to_le16(v); // simétrico en x86/x64
}

// ── Tamaño del paquete por tipo ─────────────────────────────────

int protocol_packet_size(PacketType type) {
    switch (type) {
        case PacketType::JOIN:
            return static_cast<int>(sizeof(PacketJoin));
        case PacketType::JOIN_ACK:
            return static_cast<int>(sizeof(PacketJoinAck));
        case PacketType::PLAYER_STATE:
            return static_cast<int>(sizeof(PacketPlayerState));
        case PacketType::KEEP_ALIVE:
            return static_cast<int>(sizeof(PacketKeepAlive));
        case PacketType::DISCONNECT:
            return static_cast<int>(sizeof(PacketDisconnect));
    }
    return 0;
}

// ── Validación de encabezado ────────────────────────────────────

bool protocol_validate_header(const uint8_t* data, int length) {
    if (data == nullptr || length < 1) return false;

    PacketType type = static_cast<PacketType>(data[0]);

    // Verificar que el tipo está en el rango válido.
    switch (type) {
        case PacketType::JOIN:
        case PacketType::JOIN_ACK:
        case PacketType::PLAYER_STATE:
        case PacketType::KEEP_ALIVE:
        case PacketType::DISCONNECT:
            break;
        default:
            return false; // tipo desconocido
    }

    // Verificar que la longitud coincide con el tamaño esperado.
    int expected = protocol_packet_size(type);
    return length == expected;
}

// ── Serialización de PacketPlayerState ──────────────────────────

int protocol_serialize_player_state(const PacketPlayerState* pkt,
                                    uint8_t* out, int out_size) {
    if (pkt == nullptr || out == nullptr) return 0;

    int required = static_cast<int>(sizeof(PacketPlayerState));
    if (out_size < required) return 0;

    copy_bytes(out, reinterpret_cast<const uint8_t*>(pkt), required);
    return required;
}

// ── Deserialización de PacketPlayerState ─────────────────────────

const PacketPlayerState* protocol_deserialize_player_state(
    const uint8_t* data, int length) {
    // Se reutiliza un buffer estático por frame para evitar allocaciones.
    // El buffer es grande para soportar alineación.
    static uint8_t buffer[sizeof(PacketPlayerState)];

    if (data == nullptr || length < 1) return nullptr;

    PacketType type = protocol_parse_type(data, length);
    if (type != PacketType::PLAYER_STATE) return nullptr;

    int expected = static_cast<int>(sizeof(PacketPlayerState));
    if (length < expected) return nullptr;

    copy_bytes(buffer, data, expected);

    return reinterpret_cast<const PacketPlayerState*>(buffer);
}

// ── Parsear tipo desde primer byte ──────────────────────────────

PacketType protocol_parse_type(const uint8_t* data, int length) {
    if (data == nullptr || length < 1) return PacketType::JOIN;

    return static_cast<PacketType>(data[0]);
}

} // namespace starlight::net
