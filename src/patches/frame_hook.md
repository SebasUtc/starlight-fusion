# Hook de Frame — Starlight Fusion

## Resumen

Starlight Fusion se integra con Nebula suscribiéndose al evento
`NEBULA_MOD_EVENT_FRAME` (valor 0 en la enumeración
`NebulaModEvent`). Este evento se dispara **cada frame**, en todas
las escenas, incluyendo menús.

## Flujo por Frame

```
┌──────────────────────────────────────────────────────────────┐
│  Nebula dispara NEBULA_MOD_EVENT_FRAME                       │
│  (cada frame, antes del renderizado)                         │
└────────────────────┬─────────────────────────────────────────┘
                     │
                     ▼
┌──────────────────────────────────────────────────────────────┐
│  on_frame()                                                  │
│  ─────────                                                     │
│  1. Verificar si la red está lista.                          │
│  2. Leer estado local del jugador (posición, rotación).      │
│  3. Llamada a starlight_net_frame().                         │
└────────────────────┬─────────────────────────────────────────┘
                     │
                     ▼
┌──────────────────────────────────────────────────────────────┐
│  starlight_net_frame()                                       │
│  ─────────────                                               │
│  1. transport_recv() — recibir paquetes UDP.                 │
│     └─ dispatch a handlers:                                  │
│        • on_join_packet      — nuevos jugadores.             │
│        • on_player_state_packet — actualizar posición.       │
│        • on_keep_alive       — mantenimiento de conexión.    │
│  2. player_mark_inactive() — marcar jugadores desconectados. │
│  3. Enviar estado local (~25 Hz, cada 4 frames).            │
│     └─ serializa PacketPlayerState.                          │
│     └─ transport_send() → UDP no bloqueante.                 │
└────────────────────┬─────────────────────────────────────────┘
                     │
                     ▼
┌──────────────────────────────────────────────────────────────┐
│  starlight_player_frame()  (dentro de player_update_remote)  │
│  ─────────────────────                                         │
│  Para cada jugador remoto activo:                              │
│  • Actualizar target_pos/target_rot desde paquete.            │
│  • Interpolar current_pos/current_rot hacia target.           │
│  • Aplicar snap si distancia > snap_threshold (400.0f).       │
│  • Escribir en el mundo del juego antes del renderizado.      │
└──────────────────────────────────────────────────────────────┘
```

## Integración con Nebula

### Suscripción al evento

```cpp
nebula_mod_subscribe(NEBULA_MOD_EVENT_FRAME, on_frame, nullptr);
```

- `NEBULA_MOD_EVENT_FRAME` es el valor `0` en la enumeración
  `NebulaModEvent` de `nebula_mod_api.h`.
- El callback tiene la firma:
  `void (*NebulaModCallback)(const NebulaModEventData* data, void* user)`
- Los callbacks suscritos al mismo evento se ejecutan en orden de
  suscripción. Nada que hagan los callbacks modifica el evento.

### Ciclo de vida

| Evento Nebula       | Acción de Starlight                      |
|---------------------|------------------------------------------|
| `nebula_mod_init()` | Parsear `--host`/`--join`, iniciar red, suscribirse. |
| `FRAME`             | Ejecutar `starlight_net_frame()` cada frame. |
| Mod desactivado     | `starlight_net_cleanup()` → desconectar. |

## Parámetros de Línea de Comandos

| Argumento   | Descripción                             | Valor por defecto |
|-------------|-----------------------------------------|-------------------|
| `--host <puerto>` | Iniciar como servidor (anfitrión) | Puerto `9000`     |
| `--join <ip:puerto>` | Unirse a un servidor remoto     | Puerto `9000`     |

Ejemplos:
```bash
--host 9000
--join 192.168.1.100
--join 192.168.1.100:9000
```

## Tabla de Jugadores

- `g_players[4]` — 1 local (índice 0) + hasta 3 remotos (índices 1-3).
- `LUMA_PLAYER_MOST_EXTRA = 3` jugadores extra máximo.
- Cada jugador remoto se crea con `LumaPlayerService::make()` al recibir
  un `JOIN_ACK`.
- Se eliminan con `LumaPlayerService::remove()` al desconectarse.

## Interpolación LERP

- **Velocidad**: `lerp_speed = 8.0f` (factor por frame a 100fps).
- **Timeout**: `timeout_ms = 3000` (ms sin paquetes → jugador inactivo).
- **Snap threshold**: `400.0f` (~4 metros en escala SMG, donde
  1.0 unidad = 1 cm). Si la distancia entre `current` y `target`
  supera este umbral, se salta directamente al target en lugar de
  interpolar.

## Rendimiento

- Envío de estado: ~25 Hz (cada 4 frames a 100fps objetivo).
- Recepción: no bloqueante, se procesa todo lo disponible cada frame.
- UDP con `ioctlsocket(FIONBIO)` para evitar bloqueos en el hilo de
  renderizado de Nebula.
