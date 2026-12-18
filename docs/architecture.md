# Architecture

How the Aster repository is put together. For the language itself see `docs/language.md`; for the
boundary hosts use, `docs/host-api.md`.

## Layout

```text
src/script/aster_script.{h,cpp}   the language: lexer, parser, compiler, VM
src/script/aster_abi.{h,cpp}      the C ABI over it
src/stdlib/                      the standard library (io, file, os, time) as host modules
src/packages/                    the package manager (semver, manifests, zips, roots)
tools/aster.cpp                  the command line
tools/host_modules.h             the CLI's generic host surface (engine modules as stubs)
examples/engine_host.cpp         a minimal game-engine host on the C ABI
tests/                           the ABI and package tests
docs/                            this documentation
```

CMake targets: `aster` (`aster_core.lib`, the static language), `aster_shared` (`aster.dll`, the
same language as a shared library exporting the ABI), `aster_packages` and `aster_cli`
(`aster.exe`).

## The language pipeline

```text
script.ascript
      │  lexer + parser (one pass, byte offsets kept)
      ▼
 bytecode per callback phase  +  member / class / state tables
      │
      ▼
 AsterProgram        immutable, shareable, introspectable
      │  asterCreateState
      ▼
 AsterScriptState    fields, variables, heaps, timers, stack
      │  runCode
      ▼
 host callbacks      properties, objects, clips, states, other scripts, logs
```

`AsterScriptCompiler` compiles source in one pass:

1. A hand-written lexer/parser reads the source, keeping byte offsets for every construct.
2. While parsing, it emits instructions into a small bytecode: one `std::vector<Instruction>` per
   callback phase (`AsterScriptPhase`: start, update, enter, exit, marker), plus code for
   functions and methods.
3. The compiled `AsterProgram` (opaque outside the language) holds the code, the member table,
   classes/interfaces, imports, exposed fields, states, transitions, clip slots, the source text
   and the insert positions for tools (`blockEnds`).
4. `runCode` executes the bytecode with a stack, a call frame, local slots and the heaps in
   `AsterScriptState`. Every callback run has an instruction budget (100000) so a runaway script
   stops with an error instead of hanging the host.

Expressions compile to stack code; conditions compile comparisons with jump patching for
`&&` / `||` short circuits; loops patch their back and exit jumps. `switch`, `for`-each and the
state machine are compiled the same way.

## The value model

One runtime slot per value. Plain numbers are floats; everything else - strings, vectors, groups
and class instances - is a handle encoded as a NaN-tagged float pointing into heaps on the state
(`strings`, `vectors`, `groups`, `instances`). That is what lets any value pass, return, alias or
be stored in a group without changing the stack type. There is no garbage collection: objects
live until the run stops.

`struct` values copy on store; class instances are references and compare by identity; strings
are interned, so equal text is one handle and `==` compares the text.

## Design principles

- **The core is host-agnostic.** No module name, file path or engine concept is compiled into the
  language; the host describes its surface as data.
- **The boundary is C and versioned.** Opaque handles, floats and C strings; failures are return
  codes plus a message buffer; `ASTER_ABI_VERSION` guards the shape.
- **Programs are immutable, states are not.** Compile once, run many instances.
- **Errors never cross as exceptions.** Compile and runtime errors become text with a source line.
- **Everything is bounded.** 100000 instructions per callback, guarded loops, no host hang.
- **One value slot.** Numbers are floats; everything else is a tagged handle, so values compose
  uniformly.

## The ABI boundary

`aster_abi.cpp` wraps the C++ API in opaque handles:

- `AsterLibrary` - the version handle (an empty object for now).
- `AsterCompiledProgram` - owns `shared_ptr<const AsterProgram>`.
- `AsterRuntimeState` - owns an `AsterScriptState`.

Nothing C++ crosses the boundary: values are floats and C strings, failures are `0` plus a message
buffer, and host behavior comes in as C function-pointer tables (`AsterHost`,
`AsterHostModules`). The ABI is versioned (`ASTER_ABI_VERSION`); a host calls `asterAbiVersion`
before anything else and `asterCreateLibrary` refuses a mismatch.

The host-facing design rule is that the language core knows nothing about any host: engine
modules (Camera, Animation, Ui, ...) are described by the *host* as data - names, clip slots,
property rules - and everything else (property reads and writes, object ids, clip layers, state
entry, cross-script access, logs) arrives through the host table.

## Packages

`src/packages/` implements semantic versions and ranges, the `package.aster` manifest, a safe zip
reader/writer, install roots, a backtracking dependency resolver and `PackageManager` (install,
build, list, consistency, lockfile). See `docs/packages.md`.

## Tests

`tests/aster_abi_test.cpp` exercises the ABI end to end (version handshake, compile errors, host
and module callbacks, event payloads, timers). `tests/package_test.cpp` covers versions,
manifests, zip reading, installing, roots and consistency. The engine's own test suite exercises
the language's semantics extensively through the C++ API.

Run them with:

```powershell
cmake --build out/build/x64-debug
ctest --test-dir out/build/x64-debug --output-on-failure
```
