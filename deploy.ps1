$buildDll = "D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\build\code\windows-x64\mod.dll"
$lumaSrc = "D:\Mario galaxy multi dev\starlight-fusion\starlight-fusion\StarlightFusion.luma"
$nebulaMod = "D:\Mario galaxy multi dev\repos\nebula\mods\StarlightFusion.luma"
$hostMod = "D:\Mario galaxy multi dev\starlight-fusion\test_profiles\host\settings\mods\starlight-fusion\code\windows-x64\mod.dll"
$clientMod = "D:\Mario galaxy multi dev\starlight-fusion\test_profiles\client\settings\mods\starlight-fusion\code\windows-x64\mod.dll"

Copy-Item -Path $buildDll -Destination $nebulaMod -Force
Write-Host "Deployed mod.dll -> nebula mods"

Copy-Item -Path $buildDll -Destination $hostMod -Force
Copy-Item -Path $buildDll -Destination $clientMod -Force
Write-Host "Deployed mod.dll -> test_profiles"

Get-Process -Name "Nebula*" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

Get-ChildItem "D:\Mario galaxy multi dev\starlight-fusion\test_profiles\logs\*.log" -ErrorAction SilentlyContinue | Remove-Item -Force
Write-Host "Logs cleared"
Write-Host "=== Deploy complete ==="