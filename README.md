# Aster

The Aster language: a small scripting language with a C ABI that hosts (such as games and
editors) embed. This repository is the language itself - compiler, VM, the ABI, the command line
and the toolchain package manager. Engine-specific modules (cameras, animation, UI, ...) are the
host's business and live with the host, not here.

## Layout

```text
src/script/aster_script.{h,cpp}   the language: lexer, parser, compiler, VM
src/script/aster_abi.{h,cpp}      the C ABI hosts call through (versioned, opaque handles)
src/packages/                    toolchain / library packaging: manifests, semver, zip installs
tools/aster.cpp                  the command line
tests/                           the ABI and package tests
```

## Build

```powershell
cmake -S . -B out/build/x64-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build out/build/x64-debug
ctest --test-dir out/build/x64-debug --output-on-failure
```

This produces:

- `aster_core.lib` - the static language, for hosts that embed it,
- `aster.dll` - the shared language a toolchain folder holds,
- `aster.exe` - the command line.

## Command line

```text
aster run <file.ascript> [--frames N] [--dt seconds]   run a script
aster test [folder]                                   run every *.test.ascript under it
aster check <file.ascript> [--json]                    compile only, report diagnostics
aster package install <file.asterpkg> [--root <dir>]   install a package
aster package build <folder> [--out <file.asterpkg>]   pack a package folder
aster package list [--root <dir>]                      the installed packages
aster package check [--root <dir>]                     dependency consistency
aster version                                         the language ABI version
```

## Embedding

`src/script/aster_abi.h` is the whole surface: create a library handle, compile source into an
immutable program, create a runtime state, and execute callback phases with a host table that
tells the language what the host can do. The ABI is versioned; a host checks `asterAbiVersion`
before anything else.
