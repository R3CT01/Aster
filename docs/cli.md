# The `aster` command line

`aster.exe` is the standalone tool: run and check scripts, and manage packages. It links the
language statically, so it needs no DLL.

```text
aster <command> [arguments]
```

## Running and checking scripts

```text
aster run <file.ascript> [--frames N] [--dt seconds]
aster test [folder] [--frames N] [--dt seconds]
aster check <file.ascript> [--json]
```

- **`run`** compiles a script with stub engine modules and the standard library (`io`, `file`,
  `os`, `time`; `file` is unrestricted). It runs `entry(...)` when the script declares it, else the
  start phase, then `N` update frames (default 0) at `--dt` seconds each (default 1/60). Arguments
  after the file reach the script (`entry(group args)`, `os.argument(i)`), and `os.exit(code)` sets
  the process exit code.
- **`test`** runs every `*.test.ascript` under `folder` (default: the current directory), each on
  its own, and prints `PASS` / `FAIL`. A failure is an error or a failed `assert`. It exits 1 when
  any test failed.
- **`check`** compiles without running, and prints the diagnostics:
  - default: `path:line: severity: message`, or `path: OK`;
  - `--json`: one object for editors,
    `{"file": "...", "diagnostics": [{"file", "line", "severity", "message"}]}`.
  It exits 1 when the script does not compile.

The working directory matters: dotted includes and `include Script;` imports resolve against
`<cwd>/Assets/Scripts`, `<cwd>/Scripts`, `<cwd>/Packages` and the user package root.

### A sample session

```powershell
> aster check Assets/Scripts/LocomotionController.ascript
Assets/Scripts/LocomotionController.ascript: OK

> aster check --json Assets/Scripts/HudDemo.ascript
{"file":"Assets\\Scripts\\HudDemo.ascript","diagnostics":[
  {"file":"Assets\\Scripts\\HudDemo.ascript","line":9,"severity":"error",
   "message":"'direction' is not declared. Declare it first: float direction = ...;"}]}

> aster run demo.ascript one two
arguments: 2
written by Aster
cwd: C:\dev\Aster

> aster run Assets/Scripts/FollowCamera.ascript --frames 60

> aster test Assets/Scripts
PASS Animation.test.ascript
FAIL Movement.test.ascript
  Assertion failed: speed > 0
2 test(s), 1 failed

> aster version
Aster language ABI 2
```

`demo.ascript` is a script with an entry point:

```text
include io;
include file;
include os;

public entry(group args) {
    io.println("arguments: " + args.length);
    file.writeText("hello.txt", "written by Aster");
    io.println(file.readText("hello.txt"));
    io.println("cwd: " + os.cwd());
}
```

The JSON form is what the VS Code and Visual Studio plugins consume: one object per check, with
the file, line, severity and message of each diagnostic.

## Packages

```text
aster package install <file.asterpkg> [--root <folder>]
aster package build <folder> [--out <file.asterpkg>]
aster package list [--root <folder>]
aster package check [--root <folder>]
```

- **`install`** unpacks a package zip into the root, verifies dependency ranges against what is
  installed, and rewrites `packages.lock`.
- **`build`** packs a package folder (with its `package.aster` manifest) into an installable zip.
- **`list`** prints the installed packages (`name version`).
- **`check`** verifies the whole root is consistent with the lockfile.

`--root` defaults to `./Packages` (the project's library folder). See `docs/packages.md` for the
manifest format and install roots.

## Version

```text
aster version
```

Prints the language ABI version, e.g. `Aster language ABI 1`.
