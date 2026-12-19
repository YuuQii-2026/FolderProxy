param([switch]$Offline)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$tmp = Join-Path $root 'build\deps'
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $tmp, (Join-Path $dist 'licenses') | Out-Null

function Fetch-Verified([string]$Url, [string]$Name, [string]$Hash) {
    $target = Join-Path $tmp $Name
    if ((Test-Path -LiteralPath $target -PathType Leaf) -and (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -eq $Hash) {
        return $target
    }
    if ($Offline) { throw "Offline: missing or invalid SHA-256 for $Name" }
    Write-Host "[fetch-deps] Downloading $Name..."
    $pending = Join-Path $tmp ([Guid]::NewGuid().ToString('N') + '.partial')
    try {
        Invoke-WebRequest -Uri $Url -UseBasicParsing -OutFile $pending
        if ((Get-FileHash -LiteralPath $pending -Algorithm SHA256).Hash -ne $Hash) {
            throw "SHA-256 checksum mismatch for $Name"
        }
        Move-Item -LiteralPath $pending -Destination $target -Force
    } finally {
        if (Test-Path -LiteralPath $pending) { Remove-Item -LiteralPath $pending -Force }
    }
    return $target
}

$yaml = Fetch-Verified 'https://codeload.github.com/jbeder/yaml-cpp/zip/refs/tags/0.8.0' 'yaml-cpp.zip' '334e80ab7b52e14c23f94e041c74bab0742f2281aad55f66be2f19f4b7747071'
$core = Fetch-Verified 'https://github.com/MetaCubeX/mihomo/releases/download/v1.19.34/mihomo-windows-amd64-compatible-v1.19.34.zip' 'mihomo.zip' 'cd6738d4648cc1a5f48049a1343b697ab510889d648f045c5c780fc1ab443a79'
$tun  = Fetch-Verified 'https://www.wintun.net/builds/wintun-0.14.1.zip' 'wintun.zip' '07c256185d6ee3652e09fa55c0b673e2624b565e02c4b9091c79ca7d2f24ef51'

Expand-Archive -LiteralPath $yaml -DestinationPath $tmp -Force
Expand-Archive -LiteralPath $core -DestinationPath (Join-Path $tmp 'mihomo') -Force
Expand-Archive -LiteralPath $tun  -DestinationPath $tmp -Force

# Use the exact member of the pinned archive, never a leftover executable.
$coreExe = Join-Path $tmp 'mihomo\mihomo-windows-amd64-compatible.exe'
Copy-Item -LiteralPath $coreExe -Destination (Join-Path $dist 'mihomo.exe') -Force
Copy-Item -LiteralPath (Join-Path $tmp 'wintun\bin\amd64\wintun.dll') -Destination $dist -Force
Copy-Item -LiteralPath (Join-Path $tmp 'wintun\LICENSE.txt') -Destination (Join-Path $dist 'licenses\Wintun.txt') -Force
Copy-Item -LiteralPath (Join-Path $tmp 'yaml-cpp-0.8.0\LICENSE') -Destination (Join-Path $dist 'licenses\yaml-cpp.txt') -Force

Write-Host '[fetch-deps] Pinned dependencies ready; SHA-256 verified.'
