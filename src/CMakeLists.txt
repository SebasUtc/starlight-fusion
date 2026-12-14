# Starlight Fusion — CMakeLists.txt (Sprint 1)
# Compila el mod como DLL independiente (IMPORTABLE) para LumaCore / Nebula.
# Freestanding: cero CRT, cero ws2_32 / kernel32, código autocontenido.
# Toolchain: clang-cl (LLVM) en Windows — sin dependencias del SDK Windows.
# Salida: code/windows-x64/mod.dll

cmake_minimum_required(VERSION 3.24)
project(StarlightFusion LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ── Freestanding: sin CRT, sin librerías del sistema ───────────────
add_compile_definitions(
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
    _WINSOCK_DEPRECATED_NO_WARNINGS
)

# ── Compiler flags (compatible con clang-cl y MSVC) ──────────────
# clang-cl usa sintaxis / de MSVC para opciones de compilación/link.
# Las opciones específicas de clang se ponen con $<CXX_COMPILER_ID:Clang>
add_compile_options(
    /wd4201   # nonstandard extension: nameless struct/union (LUMA_FIELD)
    /W4
    /Od       # Debug por defecto; optimización se activa con Release
)

# Solo aplicar /Zc:preprocessor y /permissive- con MSVC (clang-cl no las necesita)
target_compile_options(StarlightFusion PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/Zc:preprocessor>
    $<$<CXX_COMPILER_ID:MSVC>:/permissive->
)

# ── Fuentes (sin starlight_transport.cpp) ────────────────────────
set(STARLIGHT_SOURCES
    net/starlight_net.cpp
    net/starlight_protocol.cpp
    net/starlight_player.cpp
    starlight_main.cpp
)

# ── DLL IMPORTABLE (sin punto de entrada CRT) ────────────────────
add_library(StarlightFusion SHARED ${STARLIGHT_SOURCES})

# Nombre de salida: mod.dll (se copiará a code/windows-x64/mod.dll)
set_target_properties(StarlightFusion PROPERTIES
    OUTPUT_NAME "mod"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../code/windows-x64"
)

# ── Linker flags (freestanding) ──────────────────────────────────
# /ENTRY:luma_mod → punto de entrada personalizado (no CRT main)
# /NODEFAULTLIB   → no link con ninguna librería del sistema/CRT
target_link_options(StarlightFusion PRIVATE
    /ENTRY:luma_mod
    /NODEFAULTLIB
)

# ── Includes ─────────────────────────────────────────────────────
target_include_directories(StarlightFusion PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    "D:/Mario galaxy multi dev/repos/nebula/native/include"
    "D:/Mario galaxy multi dev/repos/nebula/native/petari/include"
)

# ── Warnings como errores (solo release) ─────────────────────────
target_compile_options(StarlightFusion PRIVATE
    $<$<CONFIG:Release>:/WX>
)
