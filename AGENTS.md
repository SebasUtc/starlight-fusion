# Proyecto: Starlight Fusion (Mod Multiplayer & Mod Loader para Nebula)

## Rutas de Referencia (Solo Lectura)
- `../repos/nebula/`: Código fuente base del port nativo de Super Mario Galaxy.
- `../repos/sm64coopdx-ref/`: Código de referencia para estudiar la capa de red (`src/pc/network/`), sincronización de jugadores y sistema de mods (`mods/`).

## Reglas para el Agente Local
1. Todo el código nuevo se desarrolla dentro de `src/` en este repositorio (`starlight-fusion/`).
2. Si es necesario enganchar (hook) el bucle principal o el renderizado de Nebula, documenta el parche mínimo en `src/patches/` sin alterar archivos innecesarios de `../repos/nebula/`.
3. Mantén las lecturas de archivos acotadas (no leas archivos masivos ni assets binarios) para proteger la ventana de contexto de 32K tokens.
4. Sigue la arquitectura del Sprint 1 definida en `docs/SCRUM_BACKLOG.md`.