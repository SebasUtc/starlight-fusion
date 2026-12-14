@echo off
:: launch-client.cmd — Lanza Nebula en modo CLIENT
:: Uso: launch-client.cmd
setlocal

REM Rutas
set "NEBULA_EXE=D:\Mario galaxy multi dev\repos\nEbula\build\host\Nebula.exe"
set "GAME_PAK=D:\Mario galaxy multi dev\repos\nEbula\content\game.pak"
set "CLIENT_SAVES=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\client_saves"
set "CLIENT_SETTINGS=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\client"
set "CLIENT_DATA=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\client_data"
set "CLIENT_CRASHES=D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\test_profiles\client_crashes"

echo [CLIENT] Lanzando Nebula...
echo    %NEBULA_EXE%
echo.

REM Se abre una ventana de consola propia para que el log se vea
start "Nebula CLIENT" "%NEBULA_EXE%" ^
    --pak "%GAME_PAK%" ^
    --saves "%CLIENT_SAVES%" ^
    --settings "%CLIENT_SETTINGS%" ^
    --data "%CLIENT_DATA%" ^
    --crash-dumps "%CLIENT_CRASHES%"

echo [CLIENT] Proceso iniciado (ventana propia).
