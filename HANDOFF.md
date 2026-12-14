# Starlight Fusion — Documento de Relevo (Handoff)

> **Proyecto:** Mod multijugador para *Super Mario Galaxy* (RMGx) sobre el loader **Nebula** / **LumaCore**.
> **Última actualización:** 2025-12-13
> **Estado:** Bug activo en la capa de red UDP — los paquetes no parecen cruzar el handshake JOIN → JOIN_ACK.

---

## 1. Rutas exactas del entorno y archivos clave

### 1.1 Repositorio del mod

| Ruta | Descripción |
|---|---|
| `D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\` | Raíz del proyecto (clon del mod). |
| **`src\`** | Archivos fuente C++20 freestanding. |
| `src\starlight_main.cpp` | **Archivo principal** — export `luma_mod`, imports (servicios + función del juego), `starlight_start()`, `starlight_stop()`, callback `starlight_frame_callback()` registrado en `time.on_frame`. |
| `src\_fltused.cpp` | Symbol `_fltused = 0` para enlazador lld en modo freestanding. |
| `src\CMakeLists.txt` | CMake helper (no usado en el pipeline real; usamos `build-mod.ps1`). |
| **`src\net\`** | Capa de red completa. |
| `src\net\starlight_net.cpp` | `starlight_net_init()`, `starlight_net_frame()`, `on_net_event()`, `starlight_net_dispatch()` (JOIN / JOIN_ACK / PLAYER_STATE / KEEP_ALIVE / DISCONNECT). |
| `src\net\starlight_net.hpp` | Declaraciones públicas de la capa de red. |
| `src\net\starlight_protocol.cpp` | Helpers de serialización/deserialización, `protocol_validate_header()`, `protocol_parse_type()`. |
| `src\net\starlight_protocol.hpp` | Enum `PacketType`, structs `PacketJoin`, `PacketJoinAck`, `PacketPlayerState`, constantes (PACKET_MAX_SIZE). |
| `src\net\starlight_player.cpp` | Gestión de `PlayerData` (local + remotos), interpolación lineal, `player_get()`, `player_update_remote()`. |
| `src\net\starlight_player.hpp` | Estructura `PlayerData`, `InterpolationConfig`, MAX_PLAYERS=4. |
| `src\net\starlight_transport.cpp` | **NO compilar** — capa de transporte alternativa (se deja como referencia). |
| `src\net\starlight_transport.hpp` | Declaraciones de transport (no usadas). |
| `src\patches\` | Directorio para parches mínimos de hook (actualmente vacío o con notas). |
| **`luma.json`** | Manifest del mod. ID: `starlight-fusion`, versión `0.1.0`, juego `RMG`, regiones `RMGE01/RMGP01/RMGJ01`. Permite `net.local`. Opciones: `is_host` (toggle), `remote_ip` (text, default `127.0.0.1`), `port` (number, default `9000`). |
| **`build-mod.ps1`** | Script de compilación PowerShell (ver §2). |
| **`launch-test.ps1`** | Script de lanzamiento de pruebas (ver §3). |
| **`docs\SCRUM_BACKLOG.md`** | Plan de sprints / arquitectura Sprint 1. |
| **`AGENTS.md`** | Reglas del agente (solo lectura de `refs/`). |

### 1.2 Repositorio y ejecutable de Nebula

| Ruta | Descripción |
|---|---|
| `D:\Mario galaxy multi dev\repos\nebula\` | Raíz del repositorio de Nebula. |
| `build\host\Nebula.exe` | Ejecutable del host de Nebula (corre el juego con mods). |
| `content\game.pak` | Paquete principal del juego (encontrado por `launch-test.ps1` en `D:\`, `%LOCALAPPDATA%`, `%USERPROFILE%`). |
| `native\include\luma.h` | Header de LumaCore (imports, servicios, `LUMA_MOD()` macro). |
| `native\luma_net.cpp` | **Código fuente de Nebula** — capa de red: hilo I/O, `udp_open()`, `udp_turn_locked()`, `datagrams_in`, `post_locked()`, `deliver()`, `POLLIN` en `Kind::Udp`. Lectura de referencia **solo**. |
| `native\include\luma_net.h` | Declaraciones `LumaNetLocalService` (`udp_open`, `send_to`, `take_datagram`, `close`). |
| `native\src\services\mod\LumaServices.cpp` | Implementación de servicios LumaCore (mods, options, logging). Lectura de referencia. |

### 1.3 Perfiles de prueba y despliegue

| Ruta | Descripción |
|---|---|
| `D:\Mario galaxy multi dev\starlight-fusion\test_profiles\` | Raíz de perfiles de prueba. |
| `test_profiles\host\` | Perfil de prueba del **Host** — subdirectorios `data/`, `saves/`, `settings/`. |
| `test_profiles\client\` | Perfil de prueba del **Cliente** — subdirectorios `data/`, `saves/`, `settings/`. |
| `test_profiles\logs\host.log` | stdout del Host durante la prueba (redirigido por `launch-test.ps1`). |
| `test_profiles\logs\client.log` | stdout del Cliente durante la prueba. |
| `test_profiles\logs\host.err.log` | stderr del Host. |
| `test_profiles\logs\client.err.log` | stderr del Cliente. |
| `test_profiles\host\data\logs\` | Logs internos de Nebula (también contienen `[starlight]`). |
| `test_profiles\client\data\logs\` | Logs internos de Nebula. |
| **Rutas de carga de mods por Nebula:** | |
| `repos\nebula\mods\StarlightFusion.luma` | Ubicación donde `launch-test.ps1` copia el `.luma` compilado. |
| `repos\nebula\settings\mods\` | Carpeta alternativa donde Nebula busca mods (si existe). |
| **Limpieza de `.cooked`:** | Si el mod no se actualiza, limpiar archivos `.cooked` en `mods/` o `settings/mods/` y forzar reconstrucción. |

---

## 2. Flujo exacto de compilación, empaquetado y despliegue

### 2.1 Herramientas requeridas

- **clang++** (LLVM) en `C:\Program Files\LLVM\bin\clang++.exe`
- **lld-link.exe** en `C:\Program Files\LLVM\bin\lld-link.exe`
- **ld.lld.exe** en `C:\Program Files\LLVM\bin\ld.lld.exe`
- **llvm-readobj.exe** (verificación de binario)

### 2.2 Comando de compilación (freestanding)

El script `build-mod.ps1` invoca internamente:

```powershell
clang++ -std=c++20 -O0 -D_DEBUG `
  -target x86_64-pc-windows-msvc `
  -nostdlib -ffreestanding `
  -fno-exceptions -fno-rtti -fno-threadsafe-statics `
  -I "D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\src" `
  -I "D:/Mario galaxy multi dev/repos/nebula/native/include" `
  -I "D:/Mario galaxy multi dev/repos/nebula/native/petari/include" `
  -DWIN32_LEAN_AND_MEAN -D_CRT_SECURE_NO_WARNINGS -D_WINSOCK_DEPRECATED_NO_WARNINGS `
  -Wall -Wno-nonportable-system-include-path `
  -shared -fuse-ld=lld `
  -Wl,/NOENTRY,/NODEFAULTLIB,/NOIMPLIB,/Brepro,/FORCE:MULTIPLE `
  -o build\code\windows-x64\mod.dll `
  src\_fltused.cpp `
  src\net\starlight_net.cpp `
  src\net\starlight_protocol.cpp `
  src\net\starlight_player.cpp `
  src\starlight_main.cpp
```

#### Flags críticos:
| Flag | Propósito |
|---|---|
| `-nostdlib -ffreestanding` | Cero dependencias de libc/CRT. |
| `-fno-threadsafe-statics` | Evita imports de `__cxa_guard_acquire` etc. |
| `-shared` | Genera DLL exportable (`mod.dll`). |
| `/NOENTRY` | Sin `mainCRTStartup` — el punto de entrada es `luma_mod`. |
| `/NODEFAULTLIB` | No enlazar librería por defecto. |
| `/NOIMPLIB` | No generar `.lib` intermedio. |
| `/FORCE:MULTIPLE` | Tolerar símbolos duplicados (warning pero genera DLL). |

#### Archivos fuente compilados (EXACTAMENTE estos 4 + `_fltused.cpp`):
1. `_fltused.cpp`
2. `net\starlight_net.cpp`
3. `net\starlight_protocol.cpp`
4. `net\starlight_player.cpp`
5. `starlight_main.cpp`

#### ⛔ NO compilar:
- **`src\net\starlight_transport.cpp`** — capa no utilizada. Su inclusión causará símbolos duplicados y romperá el enlace.

### 2.3 Estructura del paquete `.luma`

El script `build-mod.ps1` empaqueta en `StarlightFusion.luma` (ZIP renombrado):

```
StarlightFusion.luma  (archivo ZIP)
├── luma.json
└── code\windows-x64\
    └── mod.dll
```

### 2.4 Despliegue

**Automático** (dentro de `launch-test.ps1`):
1. Busca `StarlightFusion.luma` en `D:\` recursivamente.
2. Lo copia a `repos\nebula\mods\StarlightFusion.luma` (por `Resolve-Path`).
3. Si el `.luma` ya está en destino, omite la copia.

**Manual:**
1. Compilar: `.\build-mod.ps1 [Debug|Release|Clean]`
2. Copiar `StarlightFusion.luma` a `D:\Mario galaxy multi dev\repos\nebula\mods\StarlightFusion.luma`
3. Si no aparecen cambios, eliminar archivos `.cooked` en `mods/` o `settings/mods/` antes de reiniciar Nebula.

---

## 3. Flujo de pruebas y lectura de logs

### 3.1 Lanzar prueba (automático)

```powershell
cd "D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion"
.\launch-test.ps1
```

El script (`launch-test.ps1`) ejecuta:

1. **Cierra** procesos `Nebula`, `NebulaD11`, `NebulaVk` previos.
2. **Crea** directorio `test_profiles\logs\`.
3. **Lanza HOST** con argumentos:
   ```
   --pak "D:\...\game.pak"
   --saves "D:\...\test_profiles\host\saves"
   --data "D:\...\test_profiles\host\data"
   --settings "D:\...\test_profiles\host\settings"
   --console-log 1
   ```
   El Host usa `option.is_host=1` (configurado en `test_profiles\host\settings\`).
4. **Espera 4 segundos** (puerto UDP primero).
5. **Lanza CLIENTE** con argumentos similares, pero `option.is_host=0` y `option.remote_ip=127.0.0.1`, `option.port=9000`.
6. Termina; las ventanas de Nebula permanecen abiertas.

### 3.2 Logs — dónde buscar y cómo filtrar

Los logs van a:
- **stdout:** `test_profiles\logs\host.log` / `test_profiles\logs\client.log`
- **stderr:** `test_profiles\logs\host.err.log` / `test_profiles\logs\client.err.log`
- **Internos de Nebula:** `test_profiles\host\data\logs\` / `test_profiles\client\data\logs\`

#### Filtrar ruido:
- **Ignorar:** líneas con `[vram]`, `[pace]` y otros tags internos de Nebula.
- **Buscar:** líneas con `[starlight]` (prefijo del mod) y `LumaCore` / `LumaServices` (servicios resueltos).

Comando en PowerShell para filtrar:
```powershell
Select-String -Path "test_profiles\logs\host.log" -Pattern "\[starlight\]"
Select-String -Path "test_profiles\logs\client.log" -Pattern "\[starlight\]"
```

---

## 4. Problemas ya resueltos (NO volver a tocar salvo necesidad)

### 4.1 Compilación freestanding y símbolos MSVC (`_fltused`)

**Síntoma:** El enlazador lld fallaba con errores de símbolos MSVC no resueltos relacionados con `_fltused` (variable de control de inicialización de estáticos en MSVC).

**Solución:** Archivo `src\_fltused.cpp` define `extern "C" int _fltused = 0;` y se compila como primer archivo fuente. Esto satisface al enlazador sin necesitar CRT.

### 4.2 Esquema de `luma.json` y registro de `time.on_frame`

**Síntoma:** El callback del frame no se ejecutaba.

**Solución:** Verificar que `luma.json` tiene `"format": "1.0"`, `"code.platforms": ["windows-x64"]`, y que el registro del callback en `starlight_start()` usa:
```cpp
s_time_service->on_frame(s_mod, starlight_frame_callback, reinterpret_cast<void*>(0x1u));
```

### 4.3 Crash `NEB-S06` por dereferencia nula en actores remotos

**Síntoma:** Crash `NEB-S06` al intentar desreferenciar offsets de posición/rotación en un `s_remote_actors[slot]` que era `nullptr`.

**Solución:** (1) Verificar que `s_remote_actors[slot] != nullptr` ANTES de hacer `reinterpret_cast<uint8_t*>(...)`. (2) Verificar que `g_off_pos >= 0` y que `pdata->current_pos.x != 0`. (3) Crear el actor solo cuando `world_synced` sea `true` (ver §4.5).

### 4.4 Error `net.local.send_to recibió un host incorrecto`

**Causa raíz:** El buffer devuelto por `s_mods_service->option()` es un puntero a un buffer interno compartido del juego. Cuando se llama a `core->log()` (que internamente reutiliza el mismo buffer), el valor de `option()` se sobrescribe, resultando en una IP host corrupta.

**Solución implementada en `starlight_main.cpp` (líneas 274-288):**
1. Declarar `static char s_remote_ip_persistent[48] = "127.0.0.1";`
2. Copiar inmediatamente el resultado de `option("remote_ip", ...)` a este buffer **ANTES** de cualquier llamada a `core->log()`.
3. Usar el literal `.rodata` para logs en lugar de punteros a opciones.

**Igual en `starlight_net.cpp` (líneas 48-50):**
```cpp
static char s_remote_host_buf[48] = "127.0.0.1";
static const char* s_remote_host_literal = "127.0.0.1";
```
Se copia `remote_ip` en `s_remote_host_buf` y se asigna `s_remote_host_literal = s_remote_host_buf` en `starlight_net_init()`.

### 4.5 Creación prematura de mini-Mario en el menú de archivos

**Síntoma:** Los jugadores remotos aparecían en el menú de selección de mundos (antes de entrar a una galaxia).

**Solución:** En `starlight_main.cpp` (§ `starlight_frame_callback`), el actor remoto solo se crea cuando `pdata->world_synced == true`. Esta bandera se establece solo después de que el cliente reciba el primer `PLAYER_STATE` con datos válidos.

### 4.6 Ejecución incondicional de `starlight_net_frame`

**Síntoma:** La capa de red no procesaba paquetes cuando el actor local aún no era válido (ej. al inicio).

**Solución:** En `starlight_main.cpp`, la llamada a `starlight::net::starlight_net_frame()` se ejecuta **siempre**, independientemente de `s_local_actor_valid`:
```cpp
// Paso 3: frame de red (SIEMPRE, no depende del actor)
starlight::net::starlight_net_frame(s_mod, s_net_service, now_ms, s_dt);

// Paso 3b: interpolación (solo si actor válido)
if (s_local_actor_valid) {
    starlight::net::player_update_interpolation(s_dt);
}
```

---

## 5. Estado actual exacto y bug activo

### 5.1 Síntoma del bug actual

Tras la compilación y ejecución con `launch-test.ps1`:

1. **`udp_open` devuelve éxito:** Se ve en el log del Host: `[starlight] udp open OK socket=1`.
2. **`opts` se leen correctamente:** `[starlight] opts: is_host=1 rip=127.0.0.1 port=9000` (Host) y `is_host=0` (Cliente).
3. **⚠️ No aparecen logs `[starlight]` de tráfico en red:** Después de la inicialización, NO se observan mensajes de `send_join_request`, `frame_start`, `JOIN received`, `JOIN_ACK`, ni `PLAYER_STATE` en ninguno de los logs.
4. **El callback `on_net_event` no parece dispararse**, o si lo hace, no se procesan eventos `JOIN` / `PLAYER_STATE` para completar el handshake.

### 5.2 Lo que ya verificamos en el código fuente de Nebula

Revisamos `native\luma_net.cpp` (fuente de Nebula) y encontramos:

| Componente | Hallazgo |
|---|---|
| **Hilo I/O** | Nebula tiene un hilo dedicado de I/O que procesa `POLLIN` en `Kind::Udp`. |
| **`udp_turn_locked`** | Se llama desde el hilo I/O; maneja datagramas UDP recibidos. |
| **`datagrams_in`** | Cola interna donde los datagramas recibidos se depositan antes de `deliver()`. |
| **`post_locked`** | Mecanismo de posta entre hilos para notificar eventos al hilo principal. |
| **`deliver()`** | Función que entrega los datagramas al callback `on_net_event` registrado por el mod, **pero con validación `mod_code`** — solo modulos con código válido en el handle reciben eventos. |
| **`POLLIN` en `Kind::Udp`** | El evento de poll se activa cuando hay datos disponibles en el socket UDP. |

### 5.3 Hipótesis para el bug actual

Dado que:
- `udp_open` devuelve `socket=1` (éxito)
- Las opciones se leen correctamente (`is_host=1`, `rip=127.0.0.1`, `port=9000`)
- Pero **no hay ningún log `[starlight]` posterior a la inicialización**

Las posibilidades son:

1. **El cliente no logra conectar al host UDP:** Los `send_to` del cliente pueden fallar silenciosamente (el socket existe pero `send_to` no envía).
2. **`on_net_event` no se registra correctamente con Nebula:** El callback puede no estar vinculado al socket abierto.
3. **Nebula filtra eventos por `mod_code`:** Si el handle del socket no tiene el `mod_code` correcto, `deliver()` en Nebula puede descartar los datagramas antes de llamar al callback.
4. **El socket se abre en el cliente con `open_port=0` (efímero), pero el host no sabe a qué IP responder** — el `send_join_request` envía a `127.0.0.1:9000`, pero el host necesita tener el socket abierto en ese puerto y recibir el datagrama correctamente.
5. **`starlight_net_frame` retorna temprano:** Si `s_ready` es `false` en `starlight_net_frame()`, todas las funciones de envío se saltan.

---

## 6. Primeros 3 pasos concretos para el siguiente modelo

### Paso 1 — Verificar si `send_to` del cliente está enviando paquetes

**Objetivo:** Aislar si el cliente realmente envía datagramas UDP al host.

**Acciones:**
1. Abrir `src\net\starlight_net.cpp`, función `send_join_request()` (línea ~330).
2. Agregar un log `core->log(mod, "[starlight] DIAG send_join_request: send_to ret=")` justo antes/después de la llamada a `net_svc->send_to()` (línea ~363).
3. Capturar el **valor de retorno** de `send_to()` y loguearlo.
4. Alternativa: usar **Wireshark** en `127.0.0.1` para verificar si los datagramas UDP salen del proceso Nebula cliente hacia `127.0.0.1:9000`.
5. Si el retorno es `-1` o `0`, el problema está en `send_to` → el socket existe pero no envía.
6. Si el retorno es `>0`, los paquetes salen → el problema está en la recepción.

### Paso 2 — Verificar que `on_net_event` se dispara en el host

**Objetivo:** Confirmar si el host recibe datagramos UDP y si el callback se ejecuta.

**Acciones:**
1. En `src\net\starlight_net.cpp`, la función `on_net_event()` (línea 70) ya tiene un log en la primera llamada:
   ```cpp
   static int s_event_count = 0;
   if (++s_event_count == 1 && s_core != nullptr && s_mod != nullptr) {
       s_core->log(s_mod, "[starlight] DIAG on_net_event FIRST CALL");
   }
   ```
2. **Agregar un log incondicional en la entrada de `on_net_event`:**
   ```cpp
   if (s_core && mod) s_core->log(mod, "[starlight] DIAG on_net_event CALLED");
   ```
3. **Agregar un log dentro del bucle `while(true)` en `on_net_event`:**
   ```cpp
   s_core->log(mod, "[starlight] DIAG take_datagram returned "); // + length
   ```
4. Rebuild y relanzar. Si el log `on_net_event CALLED` aparece → el callback se ejecuta. Si no → el problema está en cómo Nebula registra o dispara el callback.

### Paso 3 — Verificar que `s_ready` es `true` y `s_is_host` es correcto en `starlight_net_frame`

**Objetivo:** Asegurar que el frame de red no retorna temprano por `s_ready == false`.

**Acciones:**
1. En `starlight_net.cpp`, función `starlight_net_frame()` (línea 369):
   ```cpp
   void starlight_net_frame(const LumaMod* mod,
                            const LumaNetLocalService* net_svc,
                            uint64_t now_ms, float dt) {
       if (!s_ready) return;  // ← ESTE RETURN PUEDE ESTAR FRENANDO TODO
   ```
2. El log `DIAG frame_start` (línea 378) ya se ejecuta una sola vez al inicio, pero **solo si `s_ready == true`**.
3. Verificar en los logs del Host que aparece `[starlight] DIAG frame_start is_host=1`.
4. **Si no aparece:** `s_ready` es `false` → el problema está en `starlight_net_init()` (línea 124) en la línea `s_ready = (result == 0 && handle != 0)`.
5. **Si aparece:** El frame se ejecuta, pero la lógica `if (!s_is_host)` (cliente) o `if (s_is_host && s_joined)` (host) puede estar bloqueando el envío. Verificar `s_joined` — en el host debería ser `true` (se establece en `starlight_net_init` línea 216).

---

## Appendice: Resumen de flujo de datos

```
┌─────────────────────────────────────────────────────────────────────┐
│                    FLUJO NORMAL ESPERADO                             │
├─────────────────────────────────────────────────────────────────────┤
│                                                                      │
│  HOST (is_host=1)                                    CLIENTE          │
│                                                                  (is_host=0)│
│                                                                      │
│  starlight_start()                                               starlight_start() │
│    ├─ udp_open(port=9000) ────────────────────────────►          ├─ udp_open(port=0)│
│    ├─ s_ready = true                                                   ├─ s_ready = true│
│    ├─ s_joined = true (host se auto-join)                              └─ send_join_request() ──►│
│    └─ register on_frame_callback()                                   (cada 500ms)      │
│                                                                      │               │
│  starlight_net_frame() ◄─────────────────────────────              │
│    ├─ send_join_request()                                            │
│    │   └─ net_svc->send_to(127.0.0.1:9000) ─────────────►          │
│    │       │                                                         │
│    │       │  Datagrama UDP: PacketJoin                              │
│    │       ◄────────────────────────────────────────────────────────┤
│    │                                                                │
│  on_net_event(POLLIN)                                              │
│    └─ take_datagram()                                              │
│        └─ dispatch(PacketJoin) ──► host_assign_slot() ──►          │
│            send(PacketJoinAck) ──► net_svc->send_to() ──►          │
│                │                                                    │
│                │  Datagramo UDP: PacketJoinAck                      │
│                ◄───────────────────────────────────────────────────┤
│                                                                    │
│  on_net_event(POLLIN)                                              │
│    └─ take_datagram()                                              │
│        └─ dispatch(PacketJoinAck)                                  │
│            ├─ s_local_player_id = ack.player_id (1)                │
│            ├─ s_joined = true                                      │
│            └─ player_update_remote_join()                          │
│                                                                    │
│  starlight_net_frame() (ahora joined=true)                         │
│    └─ send_local_state() ──► net_svc->send_to(127.0.0.1:9000) ──► │
│         (cada 40ms / 25Hz)                                          │
│                                                                      │
└─────────────────────────────────────────────────────────────────────┘
```

---

> **Nota final:** Este documento es vivo. Actualizarlo cuando se resuelva el bug activo o se descubran nuevos hallazgos.
