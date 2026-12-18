# Packages and toolchains

Aster packages are zips of scripts (and optionally a language library) described by a manifest.
The same format carries project libraries and the Aster toolchain itself.

## The manifest: `package.aster`

```text
package "mygame.hud"
version 1.2.0
kind library
require aster >=0.1
require engine >=0.8
depend "mygame.core" >=1.0 <2.0
```

| Line | Meaning |
| --- | --- |
| `package "name"` | the package name: lowercase letters, digits, `.`, `_`, `-` (up to 128) |
| `version 1.2.3` | semantic version |
| `kind library` | a library of scripts (the default) |
| `kind toolchain` | a language toolchain: carries the Aster library |
| `require aster <range>` | the language version it needs |
| `require engine <range>` | the host module surface it needs |
| `depend "name" <range>` | another package it needs |

Version ranges: `*` (anything), `1.2.3` (exactly), `>=1.0 <2.0`, `>1.0.0`, `<=2.0.0`, `^1.2.0`
(`>=1.2.0 <2.0.0`), `~1.2.0` (`>=1.2.0 <1.3.0`). Several tokens combine - all must hold.

## A package on disk

```text
mygame.hud/
    package.aster
    init.ascript          # optional: runs on `import mygame.hud`
    hud/
        widgets.ascript
        theme.ascript
```

The package name is the folder's dotted name: `include mygame.hud as hud;` resolves
`mygame.hud/init.ascript` (or `mygame.hud/helpers.ascript` for `mygame.hud.helpers`).

## Installing

```powershell
> aster package build mygame.hud
Built mygame.hud-1.2.0.asterpkg

> aster package install mygame.hud-1.2.0.asterpkg
Installed into C:\dev\Aster-Engine\engine\Packages (packages.lock)

> aster package list
mygame.hud 1.2.0

> aster package check
OK
```

`install` unpacks into the root, checks the dependency ranges against what is already installed,
and rewrites the lockfile. `--root` changes the root (default `./Packages`). Installing a package
whose dependency ranges cannot be met fails with the conflict chain and changes nothing.

## Toolchain packages

A toolchain is a package with `kind toolchain`: the language DLL, the CLI, the headers and the libraries. Unlike a library it installs **side by side by version** (`<root>/<version>/`), because a host may pick any installed language version - and it writes no lockfile.

```text
aster-0.1.0-windows-x64.asterpkg
    package.aster          package "aster" / version 0.1.0 / kind toolchain
    aster.dll              the language
    aster.exe              the command line
    include/script/        aster_script.h, aster_abi.h
    include/stdlib/        std.h
    lib/                   aster_core.lib, aster_packages.lib, aster_std.lib
    docs/                  this documentation
```

`tools/package_toolchain.ps1` assembles it from a build folder:

```powershell
.\tools\package_toolchain.ps1                  # builds the three artifacts below
.\tools\package_toolchain.ps1 -NoTest          # skip the install check
```

It writes three artifacts to `out\packages\`:

| Artifact | For |
| --- | --- |
| `aster-<version>-<platform>.asterpkg` | `aster package install` (updates, versioned installs) |
| `aster-<version>-<platform>.zip` | unzip it yourself; contains `install.ps1` |
| `aster-<version>-<platform>.exe` | the CLI alone: the smallest bootstrap |

The version comes from the `VERSION` file at the repository root.

Installing on a fresh machine (which has no `aster` yet):

1. **Unzip** the `.zip` and run `install.ps1` (it copies the toolchain to
   `%APPDATA%\Aster\toolchains\aster\<version>` and offers to add it to `PATH`), or copy the folder
   there yourself. This is the bootstrap: no CLI needed.
2. **Or** put the standalone `.exe` on `PATH` first, then:

```powershell
aster package install aster-0.1.0-windows-x64.asterpkg --root "$env:APPDATA\Aster\toolchains\aster"
```

Once an `aster` is on `PATH`, the CLI and the package manager are the same tool - there is nothing
extra to install (unlike Python and pip).

## Where things live

```text
<project>/Packages/                        project libraries (one version per name)
<project>/packages.lock                    the resolved versions (and hashes)
%APPDATA%/Aster/packages/                   user-level libraries
%APPDATA%/Aster/toolchains/aster/<version>/ the Aster language, several versions side by side
```

Toolchain folders hold the language library (`aster.dll` / `libaster.so`). A host that loads the
language searches version folders highest version first, so several language versions can coexist
and a project picks one.

## Safety

Unpacking is defensive: absolute paths, `..` entries, symlinks and oversized entries are rejected,
a total size cap applies, the lockfile hash is verified, and the archive is unpacked into a
temporary folder and renamed into place.

## Resolution

Dependency resolution is a small backtracking resolver over semantic version ranges: it picks one
version per package, highest first, and undoes a choice when constraints conflict. The lockfile
pins the result so every machine opens the project identically.

## As a library

`src/packages/` is also a C++ library (`aster_packages`) for hosts that want the same behavior:
`VersionRange`, `PackageManifest`, `ZipArchive`, `PackageManager` and the root helpers in
`package_roots.h`.
