@echo off
:: launch-host.cmd — Lanza Nebula en modo HOST
:: Uso: launch-host.cmd
setlocal

REM Rutas
set "NEBULA_EXE=D:\Mario galaxy multi dev\repos\nEbula\build\host\Nebula.exe"
set "GAME_PAK=D:\Mario galaxy multi dev\repos\nEbula\content\game.pak"
set "HOST_SAVES=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\host_saves"
set "HOST_SETTINGS=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\host"
set "HOST_DATA=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\host_data"
set "HOST_CRASHES=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\host_crashes"

echo [HOST] Lanzando Nebula...
echo    %NEBULA_EXE%
echo.

REM Se abre una ventana de consola propia para que el log se vea
start "Nebula HOST" "%NEBULA_EXE%" ^
    --pak "%GAME_PAK%" ^
    --saves "%HOST_SAVES%" ^
    --settings "%HOST_SETTINGS%" ^
    --data "%HOST_DATA%" ^
    --crash-dumps "%HOST_CRASHES%"

echo [HOST] Proceso iniciado (ventana propia).
