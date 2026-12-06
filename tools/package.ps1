param(
    [Parameter(Mandatory = $true)][string]$BinaryDir,
    [string]$CompilerPath
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$version = [regex]::Match((Get-Content (Join-Path $root 'CMakeLists.txt') -Raw),
    'project\(Velo VERSION ([0-9.]+)').Groups[1].Value
$binaries = (Resolve-Path -LiteralPath $BinaryDir).Path
foreach ($name in @('Velo.exe', 'VeloEdit.exe')) {
    $file = Get-Item -LiteralPath (Join-Path $binaries $name)
    if ($file.VersionInfo.ProductVersion -ne $version) { throw "$name must be rebuilt as version $version." }
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($file.FullName))
    try {
        $reader.BaseStream.Position = 0x3c
        $offset = $reader.ReadUInt32()
        $reader.BaseStream.Position = $offset
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) { throw "$name must be an x64 PE executable." }
    } finally { $reader.Dispose() }
}
if (-not $CompilerPath) {
    $CompilerPath = @((Join-Path $root 'build/installer-tools/inno/ISCC.exe'),
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
if (-not $CompilerPath) { throw 'Inno Setup 6 compiler is required. Pass -CompilerPath or install Inno Setup.' }
& $CompilerPath /Q "/DAppVersion=$version" "/DBinaryDir=$binaries" (Join-Path $root 'installer/velo.iss')
if ($LASTEXITCODE) { throw "Installer compilation failed ($LASTEXITCODE)." }
$installer = Join-Path $root "build/installer/VeloSetup-$version.exe"
$hash = Get-FileHash -LiteralPath $installer -Algorithm SHA256
"$($hash.Hash)  VeloSetup-$version.exe" | Set-Content -LiteralPath "$installer.sha256" -Encoding ascii
Write-Host "Built $installer"
