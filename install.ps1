# Installs FloatDock for the current user (no admin): copies dist\ and starts it at logon.
#   powershell -ExecutionPolicy Bypass -File .\install.ps1 [-Build]
param([switch]$Build)
$ErrorActionPreference = 'Stop'
$dist = Join-Path $PSScriptRoot 'dist'
$dest = Join-Path $env:LOCALAPPDATA 'Programs\FloatDock'
$exe = Join-Path $dest 'floatdock.exe'

if ($Build -or -not (Test-Path "$dist\floatdock_tap.dll")) { & "$PSScriptRoot\build.ps1" }

New-Item -ItemType Directory -Force $dest | Out-Null
if (Test-Path $exe) { Start-Process $exe -ArgumentList '--off' -Wait }

# Explorer keeps an older DLL locked until it restarts, so the new one goes in under a new name
# (floatdock.exe loads the newest). Leftovers are removed on the next install.
Get-ChildItem $dest -Filter 'floatdock_tap*' | Remove-Item -Force -ErrorAction SilentlyContinue
$name = 'floatdock_tap.dll'
if (Test-Path (Join-Path $dest $name)) { $name = 'floatdock_tap_{0}.dll' -f (Get-Date -Format 'yyyyMMddHHmmss') }
Copy-Item "$dist\floatdock_tap.dll" (Join-Path $dest $name) -Force
Copy-Item "$dist\floatdock.exe" $dest -Force
if (-not (Test-Path "$dest\floatdock.ini")) { Copy-Item "$PSScriptRoot\floatdock.ini" $dest }

Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name 'FloatDock' -Value "`"$exe`""

Start-Process $exe
Write-Host "Instalado em $dest e iniciado."
