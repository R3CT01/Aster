# Installs the Aster TextMate bundle for Visual Studio (2022 / 2026).
#   .\install.ps1            install or update
#   .\install.ps1 -Remove    uninstall
# Visual Studio reads bundles from %USERPROFILE%\.vs\Extensions\<language>\ (Syntaxes, Snippets).
param([switch]$Remove)

$target = Join-Path $env:USERPROFILE '.vs\Extensions\Aster'
if ($Remove) {
    Remove-Item $target -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host "Removed $target"
    exit 0
}

# One canonical grammar, shared with the VS Code extension.
$grammar = Join-Path $PSScriptRoot '..\vscode-aster\syntaxes\aster.tmLanguage.json'
if (-not (Test-Path $grammar)) { throw "Grammar not found at $grammar" }

New-Item -ItemType Directory -Force (Join-Path $target 'Syntaxes'), (Join-Path $target 'Snippets') | Out-Null
Copy-Item $grammar (Join-Path $target 'Syntaxes\Aster.tmLanguage.json') -Force
Copy-Item (Join-Path $PSScriptRoot 'Snippets\*.tmSnippet') (Join-Path $target 'Snippets') -Force

Write-Host "Installed the Aster bundle to $target"
Write-Host "Close and reopen .aster files in Visual Studio to see the highlighting."
