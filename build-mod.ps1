# build-mod.ps1 - Compila StarlightFusion.dll y empaqueta en StarlightFusion.luma
#
# Uso:
#   .\build-mod.ps1              # Debug (por defecto)
#   .\build-mod.ps1 Release      # Release
#   .\build-mod.ps1 Clean        # Limpia build/ y output
#
# El resultado es StarlightFusion.luma en la raiz del proyecto.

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

# -- Funciones auxiliares -----------------------------------------

function Write-Header([string]$msg) {
    Write-Host ""
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host "  $msg" -ForegroundColor White
    Write-Host "============================================================" -ForegroundColor Cyan
}

function Test-CMake {
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
        Write-Host "ERROR: cmake no se encontro en el PATH." -ForegroundColor Red
        Write-Host "Instala CMake: https://cmake.org/download/" -ForegroundColor Yellow
        exit 1
    }
    if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
        Write-Host "ERROR: ninja no se encontro en el PATH." -ForegroundColor Red
        Write-Host "Instalalo con: pip install ninja  o desde https://ninja-build.org/" -ForegroundColor Yellow
        exit 1
    }
}

function Test-MSVC {
    if ($env:VCToolsVersion) {
        Write-Host "  MSVC encontrado: $env:VCToolsVersion" -ForegroundColor Green
        return $true
    }
    $VsInstall = Get-ChildItem "C:\Program Files\Microsoft Visual Studio" -ErrorAction SilentlyContinue |
                 Where-Object { $_.Name -eq "2022" } |
                 Select-Object -First 1
    if ($VsInstall) {
        Write-Host "  Visual Studio encontrado: $($VsInstall.FullName)" -ForegroundColor Green
        return $true
    }
    Write-Host "  Advertencia: No se detecto MSVC en el PATH." -ForegroundColor Yellow
    Write-Host "  Asegurate de ejecutar desde un VS Developer PowerShell." -ForegroundColor Yellow
    return $false
}

function Build-CMake {
    param([string]$CMakeConfig)

    Write-Header "Configurando CMake ($CMakeConfig)"

    $Generator = "Ninja"
    $CMakeArgs = @("-B", "$BuildDir", "-S", "$SrcDir", "-G", $Generator)

    # Ninja usa el entorno x64 de vcvars64; -A solo es valido para Visual Studio
    # Como usamos Ninja por defecto, NO agregamos -A x64 aqui.

    cmake $CMakeArgs -DCMAKE_BUILD_TYPE="$CMakeConfig"

    Write-Host "  CMake configurado en $BuildDir" -ForegroundColor Green
}

function Compile-CMake {
    param([string]$CMakeConfig)

    Write-Header "Compilando StarlightFusion ($CMakeConfig)"

    cmake --build "$BuildDir" --config "$CMakeConfig" -v --

    Write-Host "  Compilacion completada" -ForegroundColor Green
}

function Find-DLL {
    $Candidates = @(
        [System.IO.Path]::Combine($BuildDir, "bin", $Config, "StarlightFusion.dll"),
        [System.IO.Path]::Combine($BuildDir, "bin", "StarlightFusion.dll"),
        [System.IO.Path]::Combine($BuildDir, "Release", "StarlightFusion.dll"),
        [System.IO.Path]::Combine($BuildDir, "Debug", "StarlightFusion.dll"),
        [System.IO.Path]::Combine($BuildDir, "StarlightFusion.dll")
    )

    foreach ($path in $Candidates) {
        if (Test-Path $path) {
            return $path
        }
    }
    return $null
}

function Package-Luma {
    param([string]$DllPath)

    Write-Header "Empaquetando $OutputName"

    if (-not $DllPath -or -not (Test-Path $DllPath)) {
        Write-Host "ERROR: No se encontro StarlightFusion.dll" -ForegroundColor Red
        Write-Host "  Busqueda realizada en directorios de salida de CMake." -ForegroundColor Yellow
        exit 1
    }

    if (-not (Test-Path $LumaJson)) {
        Write-Host "ERROR: No se encontro luma.json en la raiz del proyecto" -ForegroundColor Red
        exit 1
    }

    # -- Crear estructura temporal ----------------------------------
    $TempDir = [System.IO.Path]::Combine($BuildDir, "_luma_staging")
    if (Test-Path $TempDir) { Remove-Item $TempDir -Recurse -Force }
    $StagedDir = [System.IO.Path]::Combine($TempDir, "code", "windows-x64")
    New-Item -ItemType Directory -Path $StagedDir -Force | Out-Null

    # -- Copiar archivos --------------------------------------------
    Copy-Item $LumaJson -Destination ([System.IO.Path]::Combine($TempDir, "luma.json")) -Force
    Copy-Item $DllPath -Destination ([System.IO.Path]::Combine($StagedDir, "StarlightFusion.dll")) -Force

    Write-Host "  luma.json      -> luma.json" -ForegroundColor Green
    Write-Host "  StarlightFusion.dll -> code/windows-x64/StarlightFusion.dll" -ForegroundColor Green

    # -- Crear ZIP temporal, renombrar a .luma ----------------------
    $TempZip = [System.IO.Path]::Combine($BuildDir, "_temp_output.zip")
    if (Test-Path $TempZip) { Remove-Item $TempZip -Force }

    Compress-Archive -Path (Get-ChildItem -Path $TempDir).FullName -DestinationPath $TempZip

    Move-Item -Path $TempZip -Destination $OutputPath -Force

    # -- Limpiar staging --------------------------------------------
    Remove-Item $TempDir -Recurse -Force

    $FileSize = (Get-Item $OutputPath).Length
    Write-Host "  Empaquetado: $OutputPath ($([math]::Round($FileSize / 1KB, 1)) KB)" -ForegroundColor Green
}

function Show-Usage {
    Write-Host ""
    Write-Host "Uso:" -ForegroundColor White
    Write-Host "  .\build-mod.ps1              # Debug" -ForegroundColor Gray
    Write-Host "  .\build-mod.ps1 Release      # Release" -ForegroundColor Gray
    Write-Host "  .\build-mod.ps1 Clean        # Limpia build/ y output" -ForegroundColor Gray
    Write-Host ""
}

# -- Main ----------------------------------------------------------

Write-Header "Starlight Fusion - Build Mod"

if ($Config -eq "Clean") {
    Write-Host "Limpiando build/ y StarlightFusion.luma..." -ForegroundColor White
    if (Test-Path $BuildDir) { Remove-Item $BuildDir -Recurse -Force }
    if (Test-Path $OutputPath) { Remove-Item $OutputPath -Force }
    Write-Host "  Limpieza completada" -ForegroundColor Green
    exit 0
}

Test-CMake
Test-MSVC
Build-CMake $Config
Compile-CMake $Config

$DllPath = Find-DLL
if (-not $DllPath) {
    Write-Host ""
    Write-Host "ERROR: StarlightFusion.dll no se encontro tras la compilacion." -ForegroundColor Red
    Write-Host "Verifica los errores de compilacion arriba." -ForegroundColor Yellow
    exit 1
}

Write-Host "  DLL encontrada: $DllPath" -ForegroundColor Green

Package-Luma $DllPath

# -- Resumen ------------------------------------------------------
Write-Header "Build completado!"
Write-Host ""
Write-Host "  Salida: $OutputPath" -ForegroundColor White
Write-Host "  Instalalo en: mods/StarlightFusion.luma" -ForegroundColor Gray
Write-Host ""
Write-Host "  Estructura del paquete:" -ForegroundColor White
Write-Host "    StarlightFusion.luma (ZIP)" -ForegroundColor Gray
Write-Host "    --- luma.json" -ForegroundColor Gray
Write-Host "    --- code/" -ForegroundColor Gray
Write-Host "        --- windows-x64/" -ForegroundColor Gray
Write-Host "            --- StarlightFusion.dll" -ForegroundColor Gray
Write-Host ""
