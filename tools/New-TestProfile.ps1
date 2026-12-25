[CmdletBinding()]
param(
    [string]$Source = 'C:/Soft/Rainmeter',
    [string]$Plugin = "$PSScriptRoot/../build/Release/HologramD3D11.dll",
    [string]$Destination = "$PSScriptRoot/../build/rainmeter-probe",
    [switch]$Probe,
    [switch]$Demo,
    [switch]$Settings
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath($Destination)
if (Test-Path -LiteralPath $root) { throw "Use a fresh disposable directory: $root" }
if (!(Test-Path -LiteralPath $Plugin -PathType Leaf)) { throw "Build the x64 plugin first: $Plugin" }
$null = New-Item -ItemType Directory -Path $root, "$root/Plugins", "$root/Skins"
foreach ($item in 'Rainmeter.exe','Rainmeter.dll','Rainmeter.exe.config','Languages','Defaults') {
    Copy-Item -LiteralPath "$Source/$item" -Destination $root -Recurse
}
Copy-Item -LiteralPath $Plugin -Destination "$root/Plugins/HologramD3D11.dll"
Copy-Item -LiteralPath "$PSScriptRoot/../skin/HologramD3D11" -Destination "$root/Skins" -Recurse
$skin = "$root/Skins/HologramD3D11/HologramD3D11.ini"
$body = [IO.File]::ReadAllText($skin).Replace(';Diagnostics=', 'Diagnostics=')
if (!$Demo) {
    # Preserve the deterministic fixture expected by the development checks.
    $body = [regex]::Replace($body, '(?m)^Model=.*$', 'Model=#@#TexturedPrism.glb')
}
if ($Probe) {
    $body = [regex]::Replace($body, '(?m)^Model=.*$', 'Model=')
}
[IO.File]::WriteAllText($skin, $body)
@"
[Rainmeter]
SkinPath=$root\Skins\
Logging=1
DisableVersionCheck=1
TrayIcon=0
Language=1033

[HologramD3D11]
Active=1
WindowX=120
WindowY=120
AlwaysOnTop=2
ClickThrough=0
Draggable=0

[HologramD3D11\Settings]
Active=$([int]$Settings.IsPresent)
WindowX=560
WindowY=300
AlwaysOnTop=2
ClickThrough=0
Draggable=1
"@ | Set-Content -LiteralPath "$root/Rainmeter.ini" -Encoding unicode
Get-Item -LiteralPath "$root/Rainmeter.exe"
