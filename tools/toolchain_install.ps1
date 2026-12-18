# Installs this Aster toolchain for the current user (it is copied into the toolchain package
# as install.ps1, next to aster.dll).
#
#   .\install.ps1               install into %APPDATA%\Aster\toolchains\aster\<version> and put it on PATH
#   .\install.ps1 -NoPath       install without changing PATH
#   .\install.ps1 -Uninstall    remove that version (and its PATH entry)
param([switch]$NoPath, [switch]$Uninstall)

$manifest = Join-Path $PSScriptRoot 'package.aster'
if (-not (Test-Path $manifest)) { throw "package.aster is missing next to this script." }
$version = (Select-String -Path $manifest -Pattern '^version\s+(.+)$').Matches[0].Groups[1].Value.Trim()
if (-not $version) { throw "package.aster has no version." }

$root = Join-Path $env:APPDATA 'Aster\toolchains\aster'
$target = Join-Path $root $version
$path = [Environment]::GetEnvironmentVariable('Path', 'User')
$parts = @($path -split ';' | Where-Object { $_ -and $_ -ne $target })
$hasPath = $path -and (($path -split ';') -contains $target)

if ($Uninstall) {
    Remove-Item $target -Recurse -Force -ErrorAction SilentlyContinue
    if ($hasPath) { [Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User') }
    Write-Host "Removed Aster $version from $target"
    exit 0
}

New-Item -ItemType Directory -Force $root | Out-Null
Remove-Item $target -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item $PSScriptRoot $target -Recurse

if (-not $NoPath) {
    if (-not $hasPath) { [Environment]::SetEnvironmentVariable('Path', (($parts + $target) -join ';'), 'User') }
    Write-Host "Added $target to your PATH (open a new terminal to use it)."
}
Write-Host "Installed Aster $version into $target"
