# Starlight Fusion — CMakeLists.txt (Sprint 1)
# Compila el mod como DLL independiente (SHARED) para Nebula/LumaCore.
# Requiere CMake 3.24+, C++20, Windows x64.

cmake_minimum_required(VERSION 3.24)
project(StarlightFusion LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
    _WINSOCK_DEPRECATED_NO_WARNINGS
)

# ── Fuentes ───────────────────────────────────────────────────────
set(STARLIGHT_SOURCES
    net/starlight_net.cpp
    net/starlight_transport.cpp
    net/starlight_protocol.cpp
    net/starlight_player.cpp
    starlight_main.cpp
)

# ── DLL SHARED ───────────────────────────────────────────────────
add_library(StarlightFusion SHARED ${STARLIGHT_SOURCES})

# Nombre del archivo de salida (sin prefijo "lib")
set_target_properties(StarlightFusion PROPERTIES
    OUTPUT_NAME "StarlightFusion"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
)

# ── Includes ─────────────────────────────────────────────────────
target_include_directories(StarlightFusion PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    "D:/Mario galaxy multi dev/repos/nebula/native/include"
    "D:/Mario galaxy multi dev/repos/nebula/native/petari/include"
)

# ── Linking ──────────────────────────────────────────────────────
target_link_libraries(StarlightFusion PRIVATE ws2_32)

# ── Compiler warnings ────────────────────────────────────────────
target_compile_options(StarlightFusion PRIVATE /W4)

# ── DLL entry point (LumaCore expects `luma_mod` to be exported) ─
# starlight_main.cpp already contains the LUMA_MOD export macro.
# No extra dllexport needed unless you add custom symbols.
