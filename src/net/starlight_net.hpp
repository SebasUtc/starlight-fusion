#pragma once

/**
 * starlight_net.hpp — API pública del módulo de red Starlight Fusion.
 *
 * Se integra con Nebula via NEBULA_MOD_EVENT_FRAME.
 * Fluje por frame: recv → dispatch → actualizar jugadores → interpolar → enviar.
 */

#include <cstdint>

namespace starlight::net {

bool starlight_net_init(bool host_mode, uint16_t port, const char* remote_ip);
void starlight_net_cleanup();
void starlight_net_frame();

bool starlight_net_is_ready();
bool starlight_net_is_host();
bool starlight_net_is_connected();

} // namespace starlight::net
