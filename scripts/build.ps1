param(
    [switch]$Clean,
    [string]$OutputPath,
    [string]$WorkPath,
    [ValidateRange(1, 32)][int]$Jobs = [Math]::Min(8, [Environment]::ProcessorCount),
    [switch]$Analyze,
    [switch]$SelfTest,
    [switch]$CoreTest,
    [switch]$UiTest
)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$work = if ($WorkPath) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($WorkPath) } else { Join-Path $root 'build' }
$deps = Join-Path $root 'build\deps'
$obj  = Join-Path $work 'obj'
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $obj | Out-Null
$outputExe = if ($OutputPath) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath) } else { Join-Path $dist 'FolderProxy.exe' }
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputExe) | Out-Null

if ($Clean) {
    Get-ChildItem -LiteralPath $obj -Filter '*.obj' -File | Remove-Item -Force
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) {
    throw 'vswhere.exe not found. Install Visual Studio 2022 with C++ Desktop Build Tools.'
}
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC x64 installation not found' }

$devcmd = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
if (!(Test-Path -LiteralPath $devcmd -PathType Leaf)) { throw 'VsDevCmd.bat not found' }

$yaml = Join-Path $deps 'yaml-cpp-0.8.0'
if (!(Test-Path -LiteralPath (Join-Path $yaml 'include\yaml-cpp\yaml.h'))) {
    throw 'Missing build/deps/yaml-cpp-0.8.0 dependency. Run .\scripts\fetch-deps.ps1 first.'
}

$projectSources = @((Get-ChildItem -LiteralPath (Join-Path $root 'src') -Filter '*.cpp' -File).FullName)
$sources = $projectSources + @((Get-ChildItem -LiteralPath (Join-Path $yaml 'src') -Filter '*.cpp' -File).FullName)

# Use one version for the application manifest and Explorer's file properties.
$manifest = Join-Path $root 'src\FolderProxy.manifest'
$assembly = [xml][IO.File]::ReadAllText($manifest)
$version = [version]$assembly.assembly.assemblyIdentity.version
$numbers = $version.ToString(4).Replace('.', ',')
$resource = @"
1 VERSIONINFO
FILEVERSION $numbers
PRODUCTVERSION $numbers
FILEOS 0x40004
FILETYPE 1
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "FileDescription", "FolderProxy"
      VALUE "FileVersion", "$version"
      VALUE "OriginalFilename", "FolderProxy.exe"
      VALUE "ProductName", "FolderProxy"
      VALUE "ProductVersion", "$($version.ToString(3))"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x0409, 1200
  END
END
"@
[IO.File]::WriteAllText((Join-Path $obj 'FolderProxy.rc'), $resource, [Text.Encoding]::ASCII)

$common = @(
    '/nologo', '/std:c++17', '/MT', '/EHsc', '/utf-8', "/MP$Jobs",
    # /O2 alone leaves CRT assertions (including the absolute filename) in yaml-cpp.
    '/DNDEBUG',
    '/DUNICODE', '/D_UNICODE', '/D_WIN32_WINNT=0x0A00', '/DYAML_CPP_STATIC_DEFINE'
)
$response = $common + @(
    '/O2', '/W3',
    ('/I"' + (Join-Path $yaml 'include') + '"'),
    ('/I"' + (Join-Path $yaml 'src') + '"'),
    ('/Fo"' + $obj + '\\"'),
    ('/Fe"' + $outputExe + '"')
)
$response += $sources | ForEach-Object { '"' + $_ + '"' }
$response += @(
    '/link', 'FolderProxy.res', '/SUBSYSTEM:WINDOWS', '/MANIFEST:EMBED',
    ('/MANIFESTINPUT:"' + $manifest + '"'),
    'advapi32.lib', 'shell32.lib', 'ole32.lib', 'uuid.lib', 'user32.lib', 'gdi32.lib',
    'gdiplus.lib', 'dwmapi.lib', 'uxtheme.lib', 'comctl32.lib', 'crypt32.lib',
    'winhttp.lib', 'fwpuclnt.lib', 'iphlpapi.lib', 'ws2_32.lib', 'rpcrt4.lib'
)

function Invoke-Compiler([string]$Stage, [string[]]$Options) {
    $rsp = Join-Path $work "$Stage.rsp"
    [IO.File]::WriteAllText($rsp, ($Options -join ' '), [Text.Encoding]::Unicode)
    # Keep PATH, INCLUDE, LIB, etc. in the compiler's child process. Repeated
    # builds in one PowerShell session must not accumulate VsDevCmd paths.
    # The working directory is $work\obj. User paths stay in the UTF-16 rsp.
    $rc = if ($Stage -eq 'build') { 'rc.exe /nologo /fo FolderProxy.res FolderProxy.rc && ' } else { '' }
    & cmd.exe /d /s /c "call `"$devcmd`" -no_logo -arch=x64 -host_arch=x64 >nul && $($rc)cl.exe @..\$Stage.rsp" 2>&1 |
        Tee-Object (Join-Path $work "$Stage.log")
    if ($LASTEXITCODE -ne 0) { throw "MSVC $Stage failed with exit code $LASTEXITCODE" }
}

Push-Location $obj
try {
    if ($Analyze) {
        $checks = $common + @(
            '/c', '/analyze:only', '/analyze:external-', '/permissive-', '/W4', '/WX',
            '/external:W0', ('/external:I"' + (Join-Path $yaml 'include') + '"')
        )
        $checks += $projectSources | ForEach-Object { '"' + $_ + '"' }
        Invoke-Compiler 'analysis' $checks
    }
    Invoke-Compiler 'build' $response
} finally {
    Pop-Location
}

if ([Diagnostics.FileVersionInfo]::GetVersionInfo($outputExe).FileVersion -ne $version.ToString(4)) {
    throw 'The executable version does not match the application manifest.'
}
# A release copied to another machine should not disclose its build paths.
# A one-byte mapping also catches UTF-16 strings at odd byte offsets in the PE.
$byteMap = [Text.Encoding]::GetEncoding(28591)
$image = $byteMap.GetString([IO.File]::ReadAllBytes($outputExe))
$privatePaths = @("$root\src\", "$root\build\", "$obj\")
if ($env:USERPROFILE) { $privatePaths += "$env:USERPROFILE\" }
foreach ($path in $privatePaths) {
    foreach ($encoding in [Text.Encoding]::UTF8, [Text.Encoding]::Unicode) {
        $needle = $byteMap.GetString($encoding.GetBytes($path))
        if ($image.IndexOf($needle, [StringComparison]::Ordinal) -ge 0) {
            throw 'Local build path embedded in FolderProxy.exe. Do not distribute this build.'
        }
    }
}
Write-Host '[build] Local path check passed (UTF-8 / UTF-16).'
Get-Item -LiteralPath $outputExe | Select-Object FullName, Length

$modes = @()
if ($CoreTest) { $modes += '--self-test-core' }
elseif ($SelfTest) { $modes += '--self-test' }
if ($UiTest) { $modes += '--self-test-ui' }
foreach ($mode in $modes) {
    $report = Join-Path $work ($mode.TrimStart('-') + '.txt')
    if (Test-Path -LiteralPath $report -PathType Leaf) { Remove-Item -LiteralPath $report -Force }
    $process = Start-Process -FilePath $outputExe -ArgumentList $mode, ('"' + $report + '"') -WorkingDirectory $work -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 0) {
        if (Test-Path -LiteralPath $report) { Get-Content -LiteralPath $report -Encoding UTF8 }
        throw "FolderProxy $mode failed with exit code $($process.ExitCode)"
    }
    Get-Content -LiteralPath $report -Encoding UTF8
}
