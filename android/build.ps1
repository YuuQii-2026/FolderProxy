param(
  [ValidateSet("arm64-v8a","x86_64")][string]$Abi="arm64-v8a",
  [ValidateSet("Preview","Release")][string]$Variant="Preview",
  [string]$Gradle="gradle",
  [switch]$Offline
)
$ErrorActionPreference="Stop"
$ndk=Join-Path $env:ANDROID_HOME "ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin"
$arch, $triple=if ($Abi -eq "arm64-v8a") { "arm64","aarch64" } else { "amd64","x86_64" }
$cc=Join-Path $ndk "$triple-linux-android29-clang.cmd"
if (!(Test-Path $cc)) { throw "Install Android NDK 28.2.13676358 first" }
$saved=$env:CC,$env:GOOS,$env:GOARCH,$env:CGO_ENABLED
$out="$PSScriptRoot\build\native\$Abi\$Abi"
New-Item -ItemType Directory -Force $out | Out-Null
Push-Location "$PSScriptRoot\core"
try {
  $env:CC=$cc
  $env:GOOS="android"
  $env:GOARCH=$arch
  $env:CGO_ENABLED="1"
  go build -mod=readonly -buildmode=c-shared -trimpath -tags "cmfa,with_gvisor" -ldflags "-s -w -checklinkname=0 -extldflags=-Wl,--pack-dyn-relocs=android+relr,--use-android-relr-tags" -o "$out\libfolder.so" .
  if ($LASTEXITCODE) {throw "Mihomo build failed"}
  Set-Location $PSScriptRoot
  $flags=@("assemble$Variant","-Pabi=$Abi","--console=plain")
  if ($Offline) { $flags+="--offline" }
  & $Gradle @flags
  if ($LASTEXITCODE) {throw "APK build failed"}
} finally {
  $env:CC,$env:GOOS,$env:GOARCH,$env:CGO_ENABLED=$saved
  Pop-Location
}
