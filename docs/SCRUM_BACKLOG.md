# Especificación Scrum: Starlight Fusion

## Requisitos Funcionales (RF)

| ID | Módulo | Descripción del Requisito | Prioridad |
| :--- | :--- | :--- | :--- |
| **RF-01** | **Core / Red** | El sistema debe permitir crear una sala (*Host*) y conectarse a ella mediante IP/puerto o relay (*Client*) en modo peer-to-peer o cliente-servidor autoritativo. | Crítica (Sprint 1) |
| **RF-02** | **Sincronización Base** | El juego debe instanciar una entidad visual para cada jugador remoto en la misma galaxia/planeta, sincronizando en tiempo real su posición 3D (x, y, z), rotación (cuaternión/ángulos), vector de gravedad y animación actual. | Crítica (Sprint 1) |
| **RF-03** | **Sincronización de Mundo** | El sistema debe replicar eventos clave de progreso entre jugadores: recolección de *Star Bits* (Trozos de Estrella), monedas, activación de interruptores, puntos de control y obtención de *Power Stars* (Superestrellas). | Alta |
| **RF-04** | **Mod Loader / API** | El mod debe incorporar un gestor modular (en C++ o Lua embebido) que cargue reglas de juego externas mediante hooks de eventos (`on_frame`, `on_player_join`, `on_star_collect`, `on_player_damage`). | Alta |
| **RF-05** | **Modo Cooperativo** | Los jugadores conectados deben poder completar galaxias en equipo compartiendo progreso de estrellas o vidas según la configuración de la sala. | Alta |
| **RF-06** | **Modo Hide & Seek** | El sistema debe incluir un modo de juego con roles (*Buscador* y *Escondido*), temporizador de preparación, detección de proximidad/contacto para captura y ocultación de indicadores en pantalla para los escondidos. | Media |
| **RF-07** | **Modo Bingo** | El mod debe generar un tablero sincronizado (ej. 5x5) con objetivos aleatorios de galaxias/estrellas, marcando casillas en tiempo real y declarando ganador al completar una línea o tablero lleno. | Media |
| **RF-08** | **Modo Randomizer** | El sistema debe permitir barajar de forma determinista (mediante una semilla compartida) la ubicación de estrelas, accesos a galaxias o *power-ups* para todos los jugadores de la sesión. | Media |
| **RF-09** | **Integración Twitch / Streaming** | El mod debe exponer un puente local (WebSocket/IRC o bot local) que reciba comandos del chat o recompensas de puntos de canal para disparar eventos en partida (ej. generar enemigos, alterar gravedad, dar/quitar *Star Bits*). | Baja |

## Requisitos No Funcionales (RNF)

| ID | Categoría | Criterio Técnico Medible |
| :--- | :--- | :--- |
| **RNF-01** | **Rendimiento (FPS)** | La capa de red y el renderizado del segundo jugador no deben reducir la tasa de fotogramas base de Nebula en más de un 10% (manteniendo 60 FPS estables en hardware objetivo). |
| **RNF-02** | **Latencia y Ancho de Banda** | El envío de paquetes de estado de jugador debe operar a una tasa fija de 20 a 30 Hz usando UDP confiable/no confiable (como ENet o sockets UDP inspirados en `sm64coopdx`), consumiendo menos de 50 KB/s por cliente. |
| **RNF-03** | **Suavizado Visual** | Las posiciones y rotaciones de jugadores remotos deben interpolarse lineal/esféricamente (*LERP/SLERP*) entre paquetes recibidos para evitar saltos visuales (*jittering*) ante latencias de hasta 120 ms. |
| **RNF-04** | **Desacoplamiento** | El código de *Starlight Fusion* debe mantenerse aislado del código fuente original de Nebula mediante interfaces/hooks definidos, facilitando actualizar el port base sin reescribir el mod. |
| **RNF-05** | **Compatibilidad Multiplataforma** | La lógica de red y modos de juego debe compilar en el mismo toolchain C/C++ de Nebula (Windows x64) sin dependencias propietarias cerradas. |

## Sprint 1: Dos Jugadores en la Misma Galaxia

- **Objetivo del Sprint (2 semanas):** Lograr que dos instancias locales o en LAN de Nebula se conecten y cada jugador vea al otro moverse, saltar y girar en tiempo real dentro de la primera galaxia.
- **T1 (Análisis de Nebula):** Identificar el bucle principal (`main loop`), la estructura de datos del jugador (posición, rotación, gravedad y animación) y cómo Nebula instancia actores en escena.
- **T2 (Capa de Transporte UDP):** Implementar un módulo de red ligero en `src/net/` (ENet o Winsock/UDP no bloqueante inspirado en `sm64coopdx-ref/src/pc/network/`) con paquetes `PKT_JOIN` y `PKT_PLAYER_STATE`.
- **T3 (Interfaz mínima de conexión):** Añadir parámetros por línea de comandos (`--host 7777` / `--join 127.0.0.1:7777`) o menú rápido para iniciar la conexión sin bloquear el hilo de renderizado.
- **T4 (Entidad Remota e Interpolación):** Clonar o instanciar un modelo visual de Mario/Luigi como actor pasivo controlado por red y interpolar su posición/rotación cada frame.
