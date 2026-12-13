# Starlight Fusion — CMakeLists.txt (Sprint 1)
# Compila el módulo de red como estática vinculada a Nebula.
# Requiere CMake 3.24+, C++20, Windows x64.

cmake_minimum_required(VERSION 3.24)
project(StarlightNet LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(WIN32_LEAN_AND_MEAN)

set(STARLIGHT_NET_SOURCES
    net/starlight_net.cpp
    net/starlight_transport.cpp
    net/starlight_protocol.cpp
    net/starlight_player.cpp
    starlight_main.cpp
)

add_library(StarlightNet STATIC ${STARLIGHT_NET_SOURCES})
target_include_directories(StarlightNet PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(StarlightNet PRIVATE ws2_32)
target_compile_options(StarlightNet PRIVATE /W4)
