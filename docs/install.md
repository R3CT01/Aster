# Installing Aster

Three ways in, from the friendliest to the most manual. All of them end with the same toolchain
folder: the language (`aster.dll`), the command line (`aster.exe` - which is also the package
manager), the headers, the libraries and the docs.

The release artifacts are built by `tools/package_toolchain.ps1` (see
[Building it yourself](#building-it-yourself)):

| Artifact | What it is |
| --- | --- |
| `aster-<version>-<platform>.zip` | the whole toolchain as a plain zip, with `install.ps1` inside |
| `aster-<version>-<platform>.exe` | the CLI alone - the smallest bootstrap |
| `aster-<version>-<platform>.asterpkg` | the toolchain as an installable package |

## 1. The zip and its installer (recommended)

Works on a machine with no Aster at all. On Windows it needs the Microsoft Visual C++ Redistributable
(x64), which most machines already have.

```powershell
# download aster-0.4.0-windows-x64.zip, then:
Expand-Archive aster-0.4.0-windows-x64.zip -DestinationPath aster

.\aster\install.ps1
# Added C:\Users\you\AppData\Roaming\Aster\toolchains\aster\0.4.0 to your PATH (open a new terminal to use it).
# Installed Aster 0.4.0 into C:\Users\you\AppData\Roaming\Aster\toolchains\aster\0.4.0

# in a new terminal:
aster version
# Aster language ABI 4
```

`install.ps1` copies the toolchain to `%APPDATA%\Aster\toolchains\aster\<version>` - where the
engine's loader searches - and adds that folder to your user `PATH` so `aster` works everywhere.

Options:

```powershell
.\aster\install.ps1 -NoPath      # install without touching PATH
.\aster\install.ps1 -Uninstall   # remove this version (and its PATH entry)
```

## 2. The standalone CLI, then the package manager

The CLI is the package manager, so one small download bootstraps everything.

```powershell
# download aster-0.4.0-windows-x64.exe and rename it to aster.exe (or put it on PATH as is)
aster package install aster-0.4.0-windows-x64.asterpkg --root "$env:APPDATA\Aster\toolchains\aster"

aster package list --root "$env:APPDATA\Aster\toolchains\aster"
# aster 0.4.0
```

Several versions live side by side in that root; hosts pick one. Once this exists, updates are
just installing a newer package.

## 3. Unzip it yourself

No scripts, no CLI - just files.

```powershell
Expand-Archive aster-0.4.0-windows-x64.zip -DestinationPath "$env:APPDATA\Aster\toolchains\aster\0.4.0"
```

The loader looks for `aster.dll` at `<root>\<version>\aster.dll` (or flat in `<root>`), so that
is enough. You can also unzip anywhere and point at it explicitly:

```powershell
$env:ASTER_LANGUAGE = "D:\tools\aster\aster.dll"
```

## Using it with the engine

The engine searches, in order:

1. `ASTER_LANGUAGE` (a path to the DLL),
2. `<project>\Toolchains\aster\<version>\` (highest first), then flat,
3. `%APPDATA%\Aster\toolchains\aster\<version>\`, then flat,
4. `Toolchains\aster\` next to `engine.exe`.

If none is found it asks you for the folder at startup (and remembers it in
`%APPDATA%\Aster\language.path`), so even route 3 only needs a folder with `aster.dll` in it.

## Verifying

```powershell
aster version
aster check my_script.ascript
aster run my_script.ascript
```

`aster version` prints the language ABI version, `check` compiles without running (exit code 1
when it does not compile), `run` executes it.

## Building it yourself

```powershell
git clone https://github.com/R3CT01/Aster.git
cd Aster
cmake -S . -B out/build/x64-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/build/x64-release

# the three artifacts in out\packages\
.\tools\package_toolchain.ps1
```

`package_toolchain.ps1` also installs the package into a test root and verifies the layout before
finishing (skip that with `-NoTest`).

## Uninstalling

```powershell
# route 1
.\aster\install.ps1 -Uninstall

# route 2 / 3
Remove-Item "$env:APPDATA\Aster\toolchains\aster\0.4.0" -Recurse
```

If you added the folder to PATH yourself, remove it from your user environment variables too.
