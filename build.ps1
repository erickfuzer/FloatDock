# Builds FloatDock into .\dist (x64, static CRT). Needs VS Build Tools with C++ + Windows SDK.
param([string]$OutDir = "$PSScriptRoot\dist")
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'Visual Studio Build Tools (C++) nao encontrado. Veja o comando winget no README.' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Componente C++ (VC.Tools.x86.x64) nao encontrado.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'

# Import the MSVC environment into this PowerShell session.
$env:PATH = "$(Split-Path $vswhere);$env:PATH"
$ErrorActionPreference = 'Continue'
$envLines = cmd /c "`"$vcvars`" >nul 2>nul && set"
$ErrorActionPreference = 'Stop'
foreach ($l in $envLines) {
    if ($l -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) { throw 'vcvars64.bat nao configurou o cl.exe' }

$bin = $OutDir
$obj = Join-Path $root 'obj'
New-Item -ItemType Directory -Force $bin, $obj | Out-Null

$common = @('/nologo', '/std:c++20', '/EHsc', '/O2', '/MT', '/W3', '/DNDEBUG', '/DUNICODE', '/D_UNICODE', '/permissive-', '/Zc:__cplusplus', "/Fo$obj\")

# Relative source paths: __FILE__ ends up in the binary and must not carry the user's folder.
Push-Location $root
try {
    & cl @common /LD src\tap\tap.cpp /link "/DEF:$root\src\tap\tap.def" "/IMPLIB:$obj\floatdock_tap.lib" "/OUT:$bin\floatdock_tap.dll" windowsapp.lib ole32.lib oleaut32.lib user32.lib dwmapi.lib
    if ($LASTEXITCODE) { throw 'Falha ao compilar floatdock_tap.dll' }

    & cl @common src\loader\loader.cpp /link "/OUT:$bin\floatdock.exe" user32.lib shell32.lib advapi32.lib
    if ($LASTEXITCODE) { throw 'Falha ao compilar floatdock.exe' }
} finally { Pop-Location }
Write-Host "OK -> $bin"
