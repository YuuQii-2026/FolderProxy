param([switch]$Clean, [string]$OutputPath)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root 'build'
$deps = Join-Path $work 'deps'
$obj  = Join-Path $work 'obj'
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $obj, $dist | Out-Null
$outputExe = if ($OutputPath) { [IO.Path]::GetFullPath($OutputPath) } else { Join-Path $dist 'FolderProxy.exe' }
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputExe) | Out-Null

if ($Clean) {
    Get-ChildItem -LiteralPath $obj -File -ErrorAction SilentlyContinue | Remove-Item -Force
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) {
    throw 'vswhere.exe not found. Install Visual Studio 2022 with C++ Desktop Build Tools.'
}
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC x64 installation not found' }

$devcmd = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
$envLines = & cmd.exe /d /s /c "`"`"$devcmd`" -no_logo -arch=x64 -host_arch=x64 >nul && set`""
if ($LASTEXITCODE -ne 0) { throw 'VsDevCmd failed' }
foreach ($line in $envLines) {
    if ($line -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process')
    }
}

$yaml = Join-Path $deps 'yaml-cpp-0.8.0'
if (!(Test-Path -LiteralPath (Join-Path $yaml 'include\yaml-cpp\yaml.h'))) {
    throw 'Missing build/deps/yaml-cpp-0.8.0 dependency. Run .\scripts\fetch-deps.ps1 first.'
}

$sources = @((Get-ChildItem -LiteralPath (Join-Path $root 'src') -Filter '*.cpp').FullName) +
           @((Get-ChildItem -LiteralPath (Join-Path $yaml 'src') -Filter '*.cpp').FullName)

$response = @(
    '/nologo', '/std:c++17', '/O2', '/MT', '/EHsc', '/utf-8', '/W3',
    '/DUNICODE', '/D_UNICODE', '/D_WIN32_WINNT=0x0A00', '/DYAML_CPP_STATIC_DEFINE',
    ('/I"' + (Join-Path $yaml 'include') + '"'),
    ('/I"' + (Join-Path $yaml 'src') + '"'),
    ('/Fo"' + $obj + '\\"'),
    ('/Fe"' + $outputExe + '"')
)
$response += $sources | ForEach-Object { '"' + $_ + '"' }
$response += @(
    '/link', '/SUBSYSTEM:WINDOWS', '/MANIFEST:EMBED',
    ('/MANIFESTINPUT:"' + (Join-Path $root 'src\FolderProxy.manifest') + '"'),
    'advapi32.lib', 'shell32.lib', 'ole32.lib', 'uuid.lib', 'user32.lib', 'gdi32.lib',
    'gdiplus.lib', 'dwmapi.lib', 'uxtheme.lib', 'comctl32.lib', 'crypt32.lib',
    'winhttp.lib', 'fwpuclnt.lib', 'iphlpapi.lib', 'ws2_32.lib', 'rpcrt4.lib'
)

$rsp = Join-Path $work 'build.rsp'
[IO.File]::WriteAllText($rsp, ($response -join ' '), [Text.Encoding]::Unicode)

Push-Location $obj
try {
    & cl.exe "@$rsp" 2>&1 | Tee-Object (Join-Path $work 'build.log')
    if ($LASTEXITCODE -ne 0) { throw "MSVC build failed with exit code $LASTEXITCODE" }
} finally {
    Pop-Location
}

Get-Item -LiteralPath $outputExe | Select-Object FullName, Length
