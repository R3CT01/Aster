# Aster for Visual Studio

Visual Studio support for `.aster` files, in two parts:

| Part | What it gives | How |
| --- | --- | --- |
| TextMate bundle | syntax highlighting, basic statement completion, snippets | plain files, no build |
| Diagnostics VSIX | `aster check` errors and warnings as squiggles | C# extension, built locally |

The engine's own `.ascript` files are covered by the AsterScript plugin in the Aster-Engine
repository; this one is for the language on its own and claims `.aster` only, so the two do not
fight over the same files.

## Highlighting and snippets

From this folder:

```powershell
.\install.ps1            # install or update
.\install.ps1 -Remove    # uninstall
```

That copies the bundle to `%USERPROFILE%\.vs\Extensions\Aster\`:

```text
.vs\Extensions\Aster\
    Syntaxes\Aster.tmLanguage.json
    Snippets\*.tmSnippet
```

Close and reopen any `.aster` files afterwards. Visual Studio loads TextMate bundles for
colorization, basic completion and snippets - grammar and snippet files only, no code.

Snippet triggers: `on_start`, `on_update`, `on_event`, `state`, `transition`, `expose-float`, `expose-bool`,
`expose-clip`, `include-script` (type it and press Tab).

## Diagnostics

```powershell
.\package.ps1    # builds AsterVsix.dll and packs Aster.vsix
```

Then in Visual Studio: **Extensions > Manage Extensions > Install from VSIX...** and pick
`Aster.vsix`.

The extension looks for the Aster command line as `aster` on `PATH`; set the `ASTER_CLI`
environment variable to an `aster.exe` path to use another one. Without the CLI the editor
reports that once and keeps the highlighting.

The project compiles against the editor assemblies of the installed Visual Studio
(`VSRoot` defaults to `C:\Program Files\Microsoft Visual Studio\18\Community`), so no VS SDK
workload is needed to build it. The icon is the engine's.

## Updating

| File | What to update |
| --- | --- |
| `../vscode-aster/syntaxes/aster.tmLanguage.json` | keywords, declarations and highlighting (shared with the VS Code extension) |
| `Snippets/*.tmSnippet` | snippet templates |
| `AsterVsix/AsterErrorTagger.cs` | diagnostics |
| `AsterVsix/source.extension.vsixmanifest` | extension identity, version, install targets |
