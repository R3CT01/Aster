# Aster

[![build](https://github.com/R3CT01/Aster/actions/workflows/build.yml/badge.svg)](https://github.com/R3CT01/Aster/actions/workflows/build.yml)

> Aster is a small embeddable scripting language - a ready-made script layer for C/C++-backed
> applications, where the host decides what a script can touch.

Aster gives an application a scripting layer without building one: a compiler and VM, classes,
interfaces and structs, strings, vectors and groups, callback phases, an animation-style state
machine, exposed fields, named timers and a package manager - behind a versioned C ABI. The
language core knows nothing about the host. Cameras, animation, UI, files: all of it is described
by the application that embeds Aster.

```text
 your application (C / C++ / Rust / ...)
        │
        │  host table: what scripts can touch        module table: what they may include
        ▼
    aster.dll ── compile ──▶ program   (immutable, shared by every instance)
        │        state   ──▶ instance  (fields, variables, timers, state machine)
        │        execute ──▶ on_start / on_update / on_enter / on_exit / on_event
        ▼
   your callbacks
```

## Why Aster

- **No language to invent.** Grammar, compiler, VM, value model and an ABI are already here.
- **The host stays in charge.** A script can only touch what you expose - properties, objects,
  clips, states, other scripts - through plain C callbacks.
- **No rebuild per script change.** Logic lives in `.ascript` files the application compiles at
  runtime.
- **One program, many instances.** A compiled program is immutable; each object gets its own
  runtime state.
- **Built for behavior.** Callback phases, a state machine, exposed fields for an editor UI,
  timers, and an instruction budget so a runaway script cannot hang the host.

## A taste

```text
include Animation;
include Ui;

expose float speed = 2;
expose clip run;
expose object target;

state Idle = locomotion;
state Running = run;
transition any -> Running when (speed > 2) fade 0.25;

on_start {
    Animation.run = run;
    Ui.lantern = 0.5;
}

on_update(deltaTime) {
    if (speed > 3) { timer("fast", 0.5); }
    if (timerFinished("fast") == 1) { log("running fast at " + speed); }
    Animation.moveSpeed = speed;
}

on_event(value) {
    if (value == 1) { speed = 4; }
}
```

## Features

| | |
| --- | --- |
| Callbacks | `on_start`, `on_update(deltaTime)`, `on_enter`, `on_exit`, `on_event(value[, extra])` |
| Values | numbers, `bool`, `string`, `vec`, `group`, `object`, `clip`, class instances |
| Declarations | typed members, locals and parameters; `public` / `private`; `const`; `enum` |
| Objects | classes, inheritance, interfaces, copyable structs, `new`, `this`, `super` |
| Structure | `namespace`, `switch`, `while`, `for`, `for ... in`, `break`, `continue` |
| Errors | `throw expression;` and `try { } catch (message) { }` |
| Behavior | `state` / `transition ... when (...) fade ...`, exposed fields, named timers |
| Built-ins | `Math`, `log` / `warning` / `error`, `assert`, `set_slider`, `vec(...)`, `group(...)` |
| Standard library | `io`, `file`, `os`, `time` - host modules, shipped as `aster_std` |
| Entry point | `public entry()` / `entry(group args)` as the command line's `main` |
| Safety | declared names only, host-validated properties, a 100000-instruction budget per callback |

## Build

```powershell
cmake -S . -B out/build/x64-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build out/build/x64-debug
ctest --test-dir out/build/x64-debug --output-on-failure
```

This produces:

- `aster_core.lib` - the static language, for hosts that embed it,
- `aster.dll` - the shared language a toolchain folder holds,
- `aster.exe` - the command line,
- `aster_host_example.exe` - a minimal game-engine host (`examples/engine_host.cpp`): a
  `Transform` module, an attached script, the frame loop and the Inspector field dump.

`tools/package_toolchain.ps1` packs the distributable toolchain (the DLL, the CLI, the headers, the libraries and these docs) into an installable `.asterpkg` - see [docs/packages.md](docs/packages.md).

## Install

Three ways in, all ending in the same toolchain folder (`aster.dll`, `aster.exe`, headers, libraries, docs):

1. **Zip + installer** - unzip `aster-<version>-<platform>.zip` and run `install.ps1`. Works with no Aster on the machine; it installs into `%APPDATA%\Aster\toolchains\aster\<version>` and offers to add it to `PATH`.
2. **CLI + package manager** - put the standalone `.exe` on `PATH`, then
   `aster package install aster-<version>-<platform>.asterpkg --root "$env:APPDATA\Aster\toolchains\aster"`.
3. **Manual** - unzip the package into `%APPDATA%\Aster\toolchains\aster\<version>\` (or anywhere and set `ASTER_LANGUAGE` to its `aster.dll`).

The full walkthrough - including how the engine finds it, verifying, and uninstalling - is in
[`docs/install.md`](docs/install.md).

## Command line

```text
aster run <file.ascript> [arguments...] [--frames N]   run a script
aster test [folder]                                   run every *.test.ascript under it
aster check <file.ascript> [--json]                    compile only, report diagnostics
aster package install <file.asterpkg> [--root <dir>]   install a package
aster package build <folder> [--out <file.asterpkg>]   pack a package folder
aster package list [--root <dir>]                      the installed packages
aster package check [--root <dir>]                     dependency consistency
aster version                                         the language ABI version
```

`aster check --json` is what editors use:

```json
{"file":"Assets\\Scripts\\HudDemo.ascript","diagnostics":[
  {"file":"Assets\\Scripts\\HudDemo.ascript","line":9,"severity":"error",
   "message":"'direction' is not declared. Declare it first: float direction = ...;"}]}
```

## Embedding

The C ABI is the stable boundary. `src/script/aster_abi.h` is the whole surface; a host:

```c
AsterLibrary* library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
AsterCompiledProgram* program = asterCompile(library, source, path, &modules, error, sizeof(error));
AsterRuntimeState* state = asterCreateState();
asterInitializeFields(program, state, error, sizeof(error));
asterExecute(&host, library, program, state, ASTER_PHASE_START, 0, 0, error, sizeof(error));
```

See [`docs/host-api.md`](docs/host-api.md) for the full walkthrough, including the host and module
tables.

## Documentation

| Document | Contents |
| --- | --- |
| [docs/install.md](docs/install.md) | installing Aster (three routes), the engine's search paths, uninstalling |
| [docs/language.md](docs/language.md) | the language reference: syntax, values, statements, callbacks, classes |
| [docs/host-api.md](docs/host-api.md) | the C ABI: handles, functions, host and module tables |
| [docs/cpp-api.md](docs/cpp-api.md) | the C++ API for hosts that link the static language |
| [docs/cli.md](docs/cli.md) | the `aster` command line |
| [docs/packages.md](docs/packages.md) | the package manifest, install roots and resolver |
| [docs/architecture.md](docs/architecture.md) | how the repository and the compiler/VM are built |

## Layout

```text
src/script/     the language and its C ABI
src/packages/   the package manager
tools/          the command line and the editor integrations
packages/       libraries to install: input (keyboard and mouse)
tests/          ABI and package tests
docs/           documentation
```

The language is ABI 4. A host checks `asterAbiVersion` before calling anything else.
