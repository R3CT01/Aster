# Aster for Visual Studio Code

Open a `.aster` file and VS Code automatically selects **Aster**. The extension adds syntax
highlighting for the Aster language, bracket matching and autoclosing, comment shortcuts, auto
indentation, snippets for callbacks, states and fields, and diagnostics (errors and warnings) from
the Aster command line.

The engine's `.ascript` files are covered by the AsterScript extension in the Aster-Engine
repository; this one claims `.aster` only.

## Diagnostics

On open and on save the extension runs:

```text
aster check --json <file>
```

with the workspace folder as the working directory. The command compiles the script without
running it and prints one JSON object with the file, line, severity and message of every
diagnostic.

`aster` must be on `PATH`, or set **Aster: Cli Path** (`aster.cliPath`) to the `aster.exe` you
built or installed. Without it, highlighting still works and the Aster output panel reports that
the command could not run.

## Local installation

Package it from this folder and install the VSIX:

```text
npx @vscode/vsce package
code --install-extension aster-0.1.0.vsix
```

VS Code 1.85 or newer is required.

## Updating the extension

| File | What to update |
| --- | --- |
| `package.json` | File extensions, language registration, settings, icon and version |
| `syntaxes/aster.tmLanguage.json` | Keywords, declarations and highlighting (shared with the Visual Studio plugin) |
| `language-configuration.json` | Comments, brackets and indentation |
| `snippets/aster.json` | Reusable script templates |
| `extension.js` | Diagnostics (the `aster check` client) |

The keyword surface lives in `src/script/aster_script.cpp` (`reservedWord` and the statement
parser). For a development preview, launch VS Code from this directory with
`code --extensionDevelopmentPath=.` and open a `.aster` file in the new window. Bump the package
version before distributing an update.
