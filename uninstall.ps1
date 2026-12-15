# Reverts the taskbar, removes the logon entry and the installed files.
$dest = Join-Path $env:LOCALAPPDATA 'Programs\FloatDock'
$exe = Join-Path $dest 'floatdock.exe'
if (Test-Path $exe) { Start-Process $exe -ArgumentList '--off' -Wait }
Remove-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name 'FloatDock' -ErrorAction SilentlyContinue
if (Test-Path $dest) { Remove-Item $dest -Recurse -Force -ErrorAction SilentlyContinue }
if (Test-Path $dest) {
    Write-Host "Desativado. A DLL segue carregada ate o explorer reiniciar; depois disso apague $dest"
} else {
    Write-Host 'Removido.'
}
