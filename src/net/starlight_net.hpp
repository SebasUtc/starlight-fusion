#pragma once

/**
 * starlight_net.hpp — API pública del módulo de red Starlight Fusion.
 *
 * Se integra con LumaCore via LUMA_SERVICE(LumaNetLocalService)
 * usando udp_open, send_to, take_datagram y el callback de eventos.
 *
 * Flujo por frame:
 *   1. LumaCore invoca el callback de eventos (DATAGRAM recibido).
 *   2. on_net_event() drena todos los datagramas y los despacha.
 *   3. starlight_net_frame(now_ms, dt) envía JOIN si es necesario,
 *      envía PacketPlayerState a ~25 Hz, y actualiza interpolación.
 */

#include <cstdint>
#include <luma.h>
#include <luma_net.h>

namespace starlight::net {

/**
 * Inicializar la capa de red.
 *
 * @param mod         Puntero al módulo LumaCore (const LumaMod*).
 * @param core        Puntero al núcleo LumaCore (para logs).
 * @param net_svc     Puntero al servicio LumaNetLocalService resuelto.
 * @param is_host     true si este nodo actúa como servidor.
 * @param port        Puerto UDP local/destino.
 * @param remote_ip   Dirección IP del peer remoto (cuando no es host).
 * @return true si se pudo abrir el socket UDP.
 */
bool starlight_net_init(const LumaMod* mod, const LumaCore* core,
                        const LumaNetLocalService* net_svc,
                        bool is_host, uint16_t port, const char* remote_ip);

/**
 * Cerrar el socket UDP y liberar recursos internos.
 */
void starlight_net_cleanup(const LumaMod* mod,
                            const LumaNetLocalService* net_svc);

/**
 * Procesar un único frame de red:
 *   - Client: reenviar PacketJoin si aún no se unió (~500 ms).
 *   - Enviar PacketPlayerState a ~25 Hz.
 *   - Interpolar jugadores remotos.
 *   - Verificar timeouts de peers activos.
 *
 * @param mod     Puntero al módulo LumaCore (const LumaMod*).
 * @param net_svc Puntero al servicio LumaNetLocalService resuelto.
 * @param now_ms  Tiempo monotónico en ms.
 * @param dt      Delta time en segundos (1.0/60.0 típico).
 */
void starlight_net_frame(const LumaMod* mod,
                         const LumaNetLocalService* net_svc,
                         uint64_t now_ms, float dt);

/**
 * Obtener el estado general de la red.
 */
bool starlight_net_is_ready();

/* Marcar el estado local como "sucedáneo": el próximo frame de red envía
 * PLAYER_STATE de inmediato (sin esperar el tick de 40 ms). Usar cuando
 * cambia el BCK del local para no perder el arranque de acciones aéreas
 * cortas (HipDropStart ~15 frames). */
void starlight_net_mark_anim_dirty();
bool starlight_net_is_host();
bool starlight_net_is_connected();

/** ID local que el cliente asigna al host (el host en el cable usa ID 0;
 *  el cliente lo reescribe a s_host_remote_id, típicamente 2). En el host
 *  devuelve 0. Útil para mapear un target de trample del espacio local al
 *  wire-id antes de enviarlo. */
uint8_t starlight_net_host_remote_id();

/**
 * Dispatch interno: maneja un paquete recibido.
 * En modo Host asigna slots y responde JOIN_ACK.
 * En modo Cliente actualiza jugadores remotos.
 */
void starlight_net_dispatch(const uint8_t* data, int length,
                            const struct LumaNetPeer* peer);

/**
 * Notificar que un peer se ha desconectado o timeout.
 */
void starlight_net_peer_lost(const struct LumaNetPeer* peer);

} // namespace starlight::net
