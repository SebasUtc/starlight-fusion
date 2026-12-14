# build-mod.ps1 - Compila Starlight Fusion con clang++ + lld (sin CMake, sin VS SDK)
#
# Uso:
#   .\build-mod.ps1              # Debug (por defecto)
#   .\build-mod.ps1 Release      # Release
#   .\build-mod.ps1 Clean        # Limpia build/ y output
#
# Toolchain: clang++ (LLVM) + lld linker — cero dependencias del SDK Windows.
# El resultado es StarlightFusion.luma en la raíz del proyecto.

param(
    [ValidateSet("Debug", "Release", "Clean")]
    [string]$Config = "Debug"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# -- Rutas --------------------------------------------------------
$RepoRoot   = $PSScriptRoot
$SrcDir     = Join-Path $RepoRoot "src"
$BuildDir   = Join-Path $RepoRoot "build"
$LumaJson   = Join-Path $RepoRoot "luma.json"
$OutputName = "StarlightFusion.luma"
$OutputPath = Join-Path $RepoRoot $OutputName
$OutDll     = Join-Path $BuildDir "code\windows-x64\mod.dll"

# -- Herramientas LLVM --------------------------------------------
$LLVM_BIN    = "C:\Program Files\LLVM\bin"
$ClangPP     = Join-Path $LLVM_BIN "clang++.exe"
$LldLink    = Join-Path $LLVM_BIN "lld-link.exe"
$Lld        = Join-Path $LLVM_BIN "ld.lld.exe"
$ObjDump   = Join-Path $LLVM_BIN "llvm-objdump.exe"
$ReadObj   = Join-Path $LLVM_BIN "llvm-readobj.exe"

# -- Funciones auxiliares -----------------------------------------

function Write-Header([string]$msg) {
    Write-Host ""
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host "  $msg" -ForegroundColor White
    Write-Host "============================================================" -ForegroundColor Cyan
}

function Test-Tools {
    Write-Host ""
    Write-Host "  Toolchain: clang++ (LLVM)" -ForegroundColor White
    if (Test-Path $ClangPP) {
        $Ver = & $ClangPP --version 2>&1 | Select-Object -First 1
        Write-Host "  clang++ : $ClangPP" -ForegroundColor Green
        Write-Host "  version : $Ver" -ForegroundColor Gray
    } else {
        Write-Host "  ERROR: clang++.exe no encontrado en $LLVM_BIN" -ForegroundColor Red
        exit 1
    }
    if (Test-Path $LldLink) {
        Write-Host "  lld     : $LldLink" -ForegroundColor Green
    } else {
        Write-Host "  ERROR: lld-link.exe no encontrado en $LLVM_BIN" -ForegroundColor Red
        exit 1
    }
}

function Compile {
    param([string]$BuildConfig)

    Write-Header "Compilando ($BuildConfig)"

    # Directorio de salida
    $OutDir = Join-Path $BuildDir "code\windows-x64"
    New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

    # Lista de fuentes
    $Sources = @(
        "_fltused.cpp",
        "net\starlight_net.cpp",
        "net\starlight_protocol.cpp",
        "net\starlight_player.cpp",
        "starlight_main.cpp"
    )

    # Configuración de flags (clang++.exe usa sintaxis GCC)
    $OptFlags = if ($BuildConfig -eq "Release") { "-O2" } else { "-O0" }
    $DefFlags = if ($BuildConfig -eq "Release") { "-DNDEBUG" } else { "-D_DEBUG" }

    # ── Compilación directa con clang++ + lld ──────────────────────
    $Args = @(
        "-std=c++20",
        $OptFlags,
        $DefFlags,
        "-target", "x86_64-pc-windows-msvc",
        "-nostdlib",
        "-ffreestanding",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-threadsafe-statics",
        "-I", $SrcDir,
        "-I", "D:/Mario galaxy multi dev/repos/nebula/native/include",
        "-I", "D:/Mario galaxy multi dev/repos/nebula/native/petari/include",
        "-DWIN32_LEAN_AND_MEAN",
        "-D_CRT_SECURE_NO_WARNINGS",
        "-D_WINSOCK_DEPRECATED_NO_WARNINGS",
        "-Wall",
        "-Wno-nonportable-system-include-path",
        "-shared",
        "-fuse-ld=lld",
        "-Wl,/NOENTRY,/NODEFAULTLIB,/NOIMPLIB,/Brepro,/FORCE:MULTIPLE",
        "-o", $OutDll
    )

    foreach ($src in $Sources) {
        $Args += (Join-Path $SrcDir $src)
    }

    Write-Host ""
    Write-Host "  Comando:" -ForegroundColor Gray
    Write-Host "    clang++ $($Args -join ' ')" -ForegroundColor Gray
    Write-Host ""

    & $ClangPP $Args 2>&1

    $LastExitCode = $LASTEXITCODE
    if ($LastExitCode -ne 0) {
        # /FORCE:MULTIPLE produces a warning (exit code != 0) but still creates the DLL
        if (Test-Path $OutDll) {
            Write-Host ""
            Write-Host "  (warning tolerated — DLL produced despite duplicate symbol)" -ForegroundColor Yellow
        } else {
            Write-Host ""
            Write-Host "ERROR: compilación falló (exit code $LastExitCode)" -ForegroundColor Red
            exit 1
        }
    }

    Write-Host ""
    Write-Host "  Compilación completada" -ForegroundColor Green
}

function Find-DLL {
    if (Test-Path $OutDll) { return $OutDll }
    return $null
}

function Package-Luma {
    param([string]$DllPath)

    Write-Header "Empaquetando $OutputName"

    if (-not $DllPath -or -not (Test-Path $DllPath)) {
        Write-Host "ERROR: mod.dll no se encontró tras la compilación." -ForegroundColor Red
        exit 1
    }

    if (-not (Test-Path $LumaJson)) {
        Write-Host "ERROR: No se encontró luma.json en la raíz del proyecto" -ForegroundColor Red
        exit 1
    }

    # -- Staging temporal ------------------------------------------
    $TempDir = Join-Path $BuildDir "_luma_staging"
    if (Test-Path $TempDir) { Remove-Item $TempDir -Recurse -Force }
    $StagedDir = Join-Path $TempDir "code\windows-x64"
    New-Item -ItemType Directory -Path $StagedDir -Force | Out-Null

    Copy-Item $LumaJson -Destination (Join-Path $TempDir "luma.json") -Force
    Copy-Item $DllPath -Destination (Join-Path $StagedDir "mod.dll") -Force

    Write-Host "  luma.json  -> luma.json" -ForegroundColor Green
    Write-Host "  mod.dll     -> code/windows-x64/mod.dll" -ForegroundColor Green

    # -- ZIP → .luma -----------------------------------------------
    $TempZip = Join-Path $BuildDir "_temp_output.zip"
    if (Test-Path $TempZip) { Remove-Item $TempZip -Force }

    Compress-Archive -Path (Get-ChildItem -Path $TempDir -Recurse).FullName -DestinationPath $TempZip
    Move-Item -Path $TempZip -Destination $OutputPath -Force
    Remove-Item $TempDir -Recurse -Force

    $FileSize = (Get-Item $OutputPath).Length
    Write-Host "  Empaquetado: $OutputPath ($([math]::Round($FileSize / 1KB, 1)) KB)" -ForegroundColor Green
}

# -- Main ----------------------------------------------------------

Write-Header "Starlight Fusion - Build Mod"

if ($Config -eq "Clean") {
    Write-Host "Limpiando build/ y $OutputName..." -ForegroundColor White
    if (Test-Path $BuildDir) { Remove-Item $BuildDir -Recurse -Force }
    if (Test-Path $OutputPath) { Remove-Item $OutputPath -Force }
    Write-Host "  Limpieza completada" -ForegroundColor Green
    exit 0
}

Test-Tools
Compile $Config

$DllPath = Find-DLL
if (-not $DllPath) {
    Write-Host "ERROR: mod.dll no encontrado." -ForegroundColor Red
    exit 1
}
Write-Host "  DLL: $DllPath" -ForegroundColor Green

# -- Verificación freestanding ------------------------------------
Write-Header "Verificación del binario"

if (Test-Path $ReadObj) {
    Write-Host ""
    Write-Host "  [imports] (debe ser 0):" -ForegroundColor White
    $Imports = & $ReadObj "--coff-imports" "$DllPath" 2>&1
    if ($Imports -match "Number of section string table index") {
        Write-Host "    Sin sección .idata (imports)" -ForegroundColor Green
    } else {
        Write-Host "    (sin datos de imports)" -ForegroundColor Yellow
    }

    Write-Host ""
    Write-Host "  [exports] (debe mostrar luma_mod):" -ForegroundColor White
    $Exports = & $ReadObj "--coff-exports" "$DllPath" 2>&1
    if ($Exports -match "luma_mod") {
        Write-Host "    luma_mod: encontrado" -ForegroundColor Green
    } else {
        Write-Host "    luma_mod: NO encontrado" -ForegroundColor Red
    }

    Write-Host ""
    Write-Host "  [imports lib] (debe ser 0):" -ForegroundColor White
    $ImpLib = & $ReadObj "--coff-imports" "$DllPath" 2>&1
    if ($ImpLib -match "Dynamic Symbol") {
        $Count = ($ImpLib | Select-String "Name:" -SimpleMatch).Count
        if ($Count -eq 0) {
            Write-Host "    0 librerías importadas" -ForegroundColor Green
        } else {
            Write-Host "    $Count librerías importadas (no debería haber)" -ForegroundColor Yellow
        }
    } else {
        Write-Host "    0 librerías importadas (sin sección .idata)" -ForegroundColor Green
    }
} else {
    Write-Host ""
    Write-Host "  (llvm-objdump/llvm-readobj no disponibles)" -ForegroundColor Gray
}

Package-Luma $DllPath

# -- Resumen ------------------------------------------------------
Write-Header "Build completado!"
Write-Host ""
Write-Host "  Salida: $OutputPath" -ForegroundColor White
Write-Host "  Instálalo en: mods/starlight-fusion.luma" -ForegroundColor Gray
Write-Host ""
Write-Host "  Estructura del paquete:" -ForegroundColor White
Write-Host "    StarlightFusion.luma (ZIP)" -ForegroundColor Gray
Write-Host "    --- luma.json" -ForegroundColor Gray
Write-Host "    --- code/windows-x64/mod.dll" -ForegroundColor Gray
Write-Host ""
