# Builds the diagnostics extension and packs it into Aster.vsix.
# Install it in Visual Studio with Extensions > Manage Extensions > Install from VSIX.
param(
    [string]$Configuration = 'Debug',
    [string]$VSRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community'
)

$project = Join-Path $PSScriptRoot 'AsterVsix\AsterVsix.csproj'
$msbuild = Join-Path $VSRoot 'MSBuild\Current\Bin\MSBuild.exe'
& $msbuild $project /p:Configuration=$Configuration /p:VSRoot=$VSRoot /v:m /nologo
if ($LASTEXITCODE) { throw 'Build failed.' }

# A VSIX is a zip: the manifest, the content types, and the payload next to them.
$output = Join-Path $PSScriptRoot "AsterVsix\bin\$Configuration"
$stage = Join-Path $PSScriptRoot 'AsterVsix\bin\vsix'
Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item -LiteralPath (Join-Path $output 'AsterVsix.dll') $stage
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'AsterVsix\source.extension.vsixmanifest') (Join-Path $stage 'extension.vsixmanifest')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'AsterVsix\[Content_Types].xml') $stage
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'AsterVsix\icon.png') $stage

$vsix = Join-Path $PSScriptRoot 'Aster.vsix'
Remove-Item $vsix -Force -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($stage, $vsix)
Write-Host "Packed $vsix"
