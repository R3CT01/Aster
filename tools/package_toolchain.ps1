# Assembles the Aster toolchain package: the language DLL, the CLI, the headers and libraries,
# packed with the package manager itself.
#
#   .\package_toolchain.ps1 [-Version 0.1.0] [-Platform windows-x64] [-BuildDir <dir>] [-Out <dir>]
#
# The result installs into a toolchain root with
#   aster package install <file> --root %APPDATA%\Aster\toolchains\aster
# where the engine's loader searches <root>\<version>\aster.dll.
param(
    [string]$BuildDir = '',
    [string]$Version = '',
    [string]$Platform = '',
    [string]$Out = '',
    [switch]$NoTest
)

$root = Split-Path $PSScriptRoot -Parent
if (-not $BuildDir) { $BuildDir = Join-Path $root 'out\build\x64-release' } # a debug build only starts where Visual Studio is
if (-not $Version) { $Version = (Get-Content (Join-Path $root 'VERSION') -Raw).Trim() }
if (-not $Out) { $Out = Join-Path $root 'out\packages' }
if (-not $Platform) {
    $os = if ($env:OS -eq 'Windows_NT') { 'windows' } elseif ($IsMacOS) { 'macos' } else { 'linux' }
    $arch = switch ($env:PROCESSOR_ARCHITECTURE) { 'AMD64' { 'x64' } 'ARM64' { 'arm64' } 'x86' { 'x86' } default { 'x64' } }
    $Platform = "$os-$arch"
}

$library = Get-ChildItem $BuildDir -File |
    Where-Object { $_.Name -in @('aster.dll', 'libaster.so', 'libaster.dylib') } | Select-Object -First 1
$cli = Get-ChildItem $BuildDir -File | Where-Object { $_.Name -in @('aster.exe', 'aster') } | Select-Object -First 1
if (-not $library) { throw "No Aster library in $BuildDir - build the project first." }
if (-not $cli) { throw "No aster command line in $BuildDir - build the project first." }

# The folder the package is made from: the toolchain exactly as it installs.
$stage = Join-Path $root 'out\toolchain\stage'
Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage, "$stage\include\script", "$stage\include\stdlib", "$stage\lib" | Out-Null

@"
package "aster"
version $Version
kind toolchain
"@ | Set-Content (Join-Path $stage 'package.aster') -NoNewline

Copy-Item $library.FullName $stage
Copy-Item $cli.FullName $stage
Copy-Item (Join-Path $root 'src\script\*.h') "$stage\include\script"
Copy-Item (Join-Path $root 'src\stdlib\*.h') "$stage\include\stdlib"
Get-ChildItem $BuildDir -File |
    Where-Object { $_.Extension -in @('.lib', '.a') -and $_.Name -match '^aster' } |
    Copy-Item -Destination "$stage\lib"
Copy-Item (Join-Path $root 'README.md') $stage
Copy-Item (Join-Path $root 'docs') $stage -Recurse
# The bootstrap installer: works without any Aster on the machine yet.
Copy-Item (Join-Path $root 'tools\toolchain_install.ps1') (Join-Path $stage 'install.ps1')

New-Item -ItemType Directory -Force $Out | Out-Null
$package = Join-Path $Out "aster-$Version-$Platform.asterpkg"
& $cli.FullName package build $stage --out $package
if ($LASTEXITCODE) { throw 'Packing failed.' }

# The same toolchain as a plain zip (unzip it yourself) and the CLI alone (the smallest bootstrap).
$zip = Join-Path $Out "aster-$Version-$Platform.zip"
Remove-Item $zip -Force -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip)
Copy-Item $cli.FullName (Join-Path $Out ("aster-$Version-$Platform" + $cli.Extension))

# Prove it installs where the loader looks.
if (-not $NoTest) {
    $testRoot = Join-Path $root 'out\toolchain\install-test'
    Remove-Item $testRoot -Recurse -Force -ErrorAction SilentlyContinue
    & $cli.FullName package install $package --root $testRoot
    if ($LASTEXITCODE) { throw 'The toolchain did not install.' }
    $installed = Join-Path $testRoot $Version
    if (-not (Test-Path (Join-Path $installed $library.Name)))
        { throw "Expected $(Join-Path $installed $library.Name)." }
    & $cli.FullName package list --root $testRoot
    Remove-Item $testRoot -Recurse -Force
}

Write-Host "Built $package"
