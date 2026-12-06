# Build the app first. Run deterministic integration checks against its current source.
$ErrorActionPreference = 'Stop'
$veloRoot = Split-Path $PSScriptRoot -Parent
Set-Location $veloRoot
foreach ($name in @('viewer', 'editor')) {
    $source = Get-Content "src/$name/$name.cpp" -Raw -Encoding UTF8
    # Expose internal state only in the generated test translation units.
    # Keep window preferences from integration tests out of the user's settings.
    $source = $source.Replace('private:', 'public:').Replace('WriteSetting(', 'TestWriteSetting(').Replace('WriteSettingString(', 'TestWriteSettingString(')
    $preamble = "#include <string>`nvoid TestWriteSetting(const wchar_t*, const wchar_t*, int) {}`nvoid TestWriteSettingString(const wchar_t*, const wchar_t*, const std::wstring&) {}`n"
    [IO.File]::WriteAllText((Join-Path $veloRoot "build/$name-testable.cpp"), $preamble + $source)
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$core = Join-Path $veloRoot 'build/x64/Release/VeloCore.lib'
if (-not (Test-Path $core)) { throw 'Run .\build.ps1 to build x64 Release before testing.' }
$lines = @('@echo off', "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`"", 'if errorlevel 1 exit /b 1')
foreach ($name in @('explorer', 'batch-editor', 'color', 'precision-editor', 'associations', 'native-formats', 'animation')) {
    $lines += "cl /nologo /std:c++20 /EHsc /MT /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Isrc/core /Isrc/editor /Isrc/viewer tests/$name.cpp /Fobuild/$name-test.obj /Febuild/$name-test.exe /link `"$core`" mscms.lib d3d11.lib dxgi.lib d2d1.lib dwrite.lib dxguid.lib windowscodecs.lib dwmapi.lib shlwapi.lib shell32.lib ole32.lib oleaut32.lib propsys.lib uuid.lib user32.lib gdi32.lib comctl32.lib advapi32.lib"
    $lines += 'if errorlevel 1 exit /b 1', "build\$name-test.exe", 'if errorlevel 1 exit /b 1'
}
$lines += 'exit /b 0'
$script = Join-Path $veloRoot 'build/test-workspace.cmd'
[IO.File]::WriteAllLines($script, $lines)
& cmd.exe /c $script
if ($LASTEXITCODE) { exit $LASTEXITCODE }
