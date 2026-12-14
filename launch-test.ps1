# launch-test.ps1
# Lanza Host y Cliente de Starlight Fusion en Nebula (desacoplados).
#
# Uso:
#   powershell -ExecutionPolicy Bypass -File launch-test.ps1
#
# Lo que hace:
#   1. Cierra cualquier Nebula.exe previo.
#   2. Crea el directorio de logs.
#   3. Lanza HOST → test_profiles/host  (ventana 1, con logs)
#   4. Espera 4 segundos (puerto UDP primero).
#   5. Lanza CLIENTE → test_profiles/client (ventana 2, con logs)
#   6. Termina al instante; las ventanas se mantienen abiertas.

$ErrorActionPreference = "Continue"

# ═══════════════════════════════════════════════════════════
# Rutas (hardcoded para evitar errores de $PSScriptRoot)
# ═══════════════════════════════════════════════════════════
$exe       = "D:\Mario galaxy multi dev\repos\nebula\build\host\Nebula.exe"
$nebDir    = "D:\Mario galaxy multi dev\repos\nebula\build\host"
$testRoot  = "D:\Mario galaxy multi dev\starlight-fusion\test_profiles"
$logDir    = Join-Path $testRoot "logs"

# ── Buscar StarlightFusion.luma en D:\ ──
$luma = Get-ChildItem -Path "D:\" -Filter "StarlightFusion.luma" -Recurse -Depth 4 -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName

Write-Host "  Pak .luma: $luma" -ForegroundColor Gray

# ── Copiar .luma al directorio de mods de Nebula ──
$nebModDir = "D:\Mario galaxy multi dev\repos\nebula\mods"
if ($luma) {
    $destLuma = Join-Path $nebModDir "StarlightFusion.luma"
    $resolvedDest = (Resolve-Path $destLuma -ErrorAction SilentlyContinue | Out-String).Trim() -replace '\s+$'
    $resolvedSrc  = (Resolve-Path $luma -ErrorAction SilentlyContinue | Out-String).Trim() -replace '\s+$'
    if ($resolvedSrc -ne $resolvedDest) {
        Copy-Item -Path $luma -Destination $destLuma -Force
        Write-Host "  → Copiado a mods/: $destLuma" -ForegroundColor Gray
    } else {
        Write-Host "  → Ya está en mods/ (sin copiar)" -ForegroundColor DarkGray
    }
} else {
    Write-Host "  ADVERTENCIA: no se encontró StarlightFusion.luma" -ForegroundColor DarkYellow
}

# ── Buscar game.pak ──
$gamePak = Get-ChildItem -Path "D:\", "$env:LOCALAPPDATA", "$env:USERPROFILE" -Filter "game.pak" -Recurse -ErrorAction SilentlyContinue |
           Select-Object -First 1 -ExpandProperty FullName

if (-not $gamePak) {
    Write-Host "ERROR: no se encontró game.pak" -ForegroundColor Red
    exit 1
}
Write-Host "  game.pak: $gamePak" -ForegroundColor Gray

# ═══════════════════════════════════════════════════════════
# 1. Cerrar procesos previos
# ═══════════════════════════════════════════════════════════
Write-Host "`n[1/5] Cerrando procesos Nebula previos..." -ForegroundColor Yellow
Get-Process -Name "Nebula","NebulaD11","NebulaVk" -ErrorAction SilentlyContinue |
    Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

# ═══════════════════════════════════════════════════════════
# 2. Crear directorio de logs
# ═══════════════════════════════════════════════════════════
Write-Host "[2/5] Creando directorio de logs..." -ForegroundColor Yellow
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
Write-Host "  Logs en: $logDir" -ForegroundColor Gray

# ═══════════════════════════════════════════════════════════
# 3. Lanzar HOST (primera ventana, abre su puerto primero)
# ═══════════════════════════════════════════════════════════
Write-Host "[3/5] Lanzando HOST..." -ForegroundColor Green
$hostErr = Join-Path $logDir "host.err.log"
$hostLog = Join-Path $logDir "host.log"

$h = Start-Process -FilePath $exe -WorkingDirectory $nebDir -ArgumentList @(
    "--pak",     "`"$gamePak`"",
    "--saves",   "`"$testRoot\host\saves`"",
    "--data",    "`"$testRoot\host\data`"",
    "--settings","`"$testRoot\host\settings`"",
    "--console-log", "1"
) -RedirectStandardOutput $hostLog -RedirectStandardError $hostErr -PassThru -ErrorAction Stop

Write-Host "  Host PID: $($h.Id)" -ForegroundColor Gray
Write-Host "  → stdout → $hostLog" -ForegroundColor Gray
Write-Host "  → stderr → $hostErr" -ForegroundColor Gray
Write-Host "  → Esperando 4 s (puerto UDP)..." -ForegroundColor Gray
Start-Sleep -Seconds 4

# ═══════════════════════════════════════════════════════════
# 4. Lanzar CLIENTE (segunda ventana)
# ═══════════════════════════════════════════════════════════
Write-Host "[4/5] Lanzando CLIENTE..." -ForegroundColor Green
$clientErr = Join-Path $logDir "client.err.log"
$clientLog = Join-Path $logDir "client.log"

$c = Start-Process -FilePath $exe -WorkingDirectory $nebDir -ArgumentList @(
    "--pak",     "`"$gamePak`"",
    "--saves",   "`"$testRoot\client\saves`"",
    "--data",    "`"$testRoot\client\data`"",
    "--settings","`"$testRoot\client\settings`"",
    "--console-log", "1"
) -RedirectStandardOutput $clientLog -RedirectStandardError $clientErr -PassThru -ErrorAction Stop

Write-Host "  Client PID: $($c.Id)" -ForegroundColor Gray
Write-Host "  → stdout → $clientLog" -ForegroundColor Gray
Write-Host "  → stderr → $clientErr" -ForegroundColor Gray

# ═══════════════════════════════════════════════════════════
# 5. Listo
# ═══════════════════════════════════════════════════════════
Write-Host ""
Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  Listo. Ambas ventanas deberían estar abiertas." -ForegroundColor White
Write-Host ""
Write-Host "  [Host]    = VENTANA 1 (se abrió primero, ~4 s antes)."
Write-Host "  [Cliente] = VENTANA 2 (se abrió después, ~4 s después)."
Write-Host ""
Write-Host "  Logs de Nebula:"
Write-Host "    Host:    $hostLog"
Write-Host "    Host:    $hostErr"
Write-Host "    Cliente: $clientLog"
Write-Host "    Cliente: $clientErr"
Write-Host ""
Write-Host "==========================================================" -ForegroundColor Cyan
