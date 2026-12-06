# Builds Velo with the CMake that ships with Visual Studio.
#   .\build.ps1                    x64 Release -> build\x64\Release\Velo.exe, VeloEdit.exe
#   .\build.ps1 -Arch arm64        Arm64 Release
#   .\build.ps1 -Installer         x64, then build\installer\VeloSetup-<version>.exe
param(
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [ValidateSet('x64', 'arm64')][string[]]$Arch = @('x64'),
    [switch]$Installer
)
$ErrorActionPreference = 'Stop'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'Visual Studio Build Tools with the C++ desktop workload is required.' }
$vs = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json) | Select-Object -First 1
if (-not $vs) { throw 'Visual Studio with the C++ desktop workload is required.' }
$cmake = Join-Path $vs.installationPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
$capabilities = & $cmake -E capabilities | ConvertFrom-Json
$major = ([version]$vs.installationVersion).Major
$generator = $capabilities.generators.name | Where-Object { $_ -like "Visual Studio $major *" } | Select-Object -First 1
if (-not $generator) { throw "This CMake does not support Visual Studio $major. Update the C++ CMake tools." }

if ($Installer) {
    $Config = 'Release'
    $Arch = @('x64')
}

foreach ($a in $Arch) {
    $build = Join-Path $PSScriptRoot "build\$a"
    $platform = if ($a -eq 'arm64') { 'ARM64' } else { 'x64' }
    & $cmake -S $PSScriptRoot -B $build -G $generator -A $platform "-DCMAKE_GENERATOR_INSTANCE=$($vs.installationPath)"
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $cmake --build $build --config $Config
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    Write-Host "Built $build\$Config\Velo.exe and VeloEdit.exe"
}

if ($Installer) {
    & (Join-Path $PSScriptRoot 'tools/package.ps1') -BinaryDir (Join-Path $PSScriptRoot 'build/x64/Release')
}
