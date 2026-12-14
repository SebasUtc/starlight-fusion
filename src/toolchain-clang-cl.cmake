# Toolchain file: clang-cl + lld-link (sin VS SDK)
# Permite compilar sin Visual Studio Build Tools ni Windows SDK

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

# ── Compilador ─────────────────────────────────────────────────
set(CMAKE_C_COMPILER   "C:/Program Files/LLVM/bin/clang-cl.exe"   CACHE STRING "" FORCE)
set(CMAKE_CXX_COMPILER "C:/Program Files/LLVM/bin/clang-cl.exe"   CACHE STRING "" FORCE)

# ── Linker (lld-link, sintaxis MSVC) ────────────────────────────
set(CMAKE_LINKER       "C:/Program Files/LLVM/bin/lld-link.exe"    CACHE STRING "" FORCE)
set(CMAKE_AR           "C:/Program Files/LLVM/bin/llvm-lib.exe"    CACHE STRING "" FORCE)

# Ninja (se sobrescribe desde build-mod.ps1)
if(NOT CMAKE_MAKE_PROGRAM)
    set(CMAKE_MAKE_PROGRAM "C:/Program Files/Unity/Hub/Editor/6000.4.2f1/Editor/Data/PlaybackEngines/AndroidPlayer/SDK/cmake/3.22.1/bin/ninja.exe" CACHE STRING "" FORCE)
endif()

# ── Sin recursos (no hay rc.exe sin SDK) ────────────────────────
set(CMAKE_RC_COMPILER "" CACHE STRING "" FORCE)

# ── Lld-link link commands (bypass vs_link_exe) ─────────────────
# Plantillas para crear DLLs con lld-link directamente
set(CMAKE_CXX_CREATE_SHARED_LIBRARY
    "CMAKE_COMMAND -E echo executing lld-link... && <CMAKE_LINKER> /nologo /dll /IMPLIB:<TARGET_IMPORT_LIB> /OUT:<TARGET> /MACHINE:X64 <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> <OBJECTS> <LINK_LIBRARIES> /ENTRY:luma_mod /NODEFAULTLIB"
    CACHE STRING "C++ create shared library")

set(CMAKE_CXX_LINK_EXECUTABLE
    "<CMAKE_LINKER> /nologo /MACHINE:X64 <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> <OBJECTS> <LINK_LIBRARIES> /OUT:<TARGET>"
    CACHE STRING "C++ link executable")

set(CMAKE_CXX_CREATE_STATIC_LIBRARY
    "<CMAKE_AR> /nologo /OUT:<TARGET> <OBJECTS>"
    CACHE STRING "C++ create static library")

# ── Flags por defecto ───────────────────────────────────────────
set(CMAKE_CXX_FLAGS_INIT     "" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE  "/O2 /DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_DEBUG    "/Od /Zi /RTC1" CACHE STRING "" FORCE)

# ── Standard ────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
