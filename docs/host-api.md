# Host API (the C ABI)

The C ABI is the stable way to embed Aster: a host loads `aster.dll` (or links `aster_core`), hands
the language script source, and calls back into it with a table of host functions. The whole
surface is declared in `src/script/aster_abi.h` - read that header next to this guide.

## Mental model

```text
AsterLibrary        one per loaded language, the version handle every call takes
AsterCompiledProgram  immutable compiled script: share it between any number of instances
AsterRuntimeState   one running instance: fields, variables, stack, timers, state machine
AsterHost           what the host can do, passed per execute call (bindings live here)
AsterHostModules    what the host offers at compile time (module names and rules)
```

A program is compiled once and is immutable; a state is the mutable half. Two objects running the
same script share the program and each have their own state.

## Conventions

- Calls that can fail return `0` (or `NULL`) and write a message into the `error` buffer. `1` means
  success.
- Host callbacks return `1` for success. On failure they write a message and return `0`; the
  language turns that into a script error at the script's line.
- Strings are UTF-8, NUL-terminated. Returned strings belong to the program or state - do not free
  them, and do not keep them after the owner is destroyed.
- Handles are opaque. `asterFreeProgram` frees a program, `asterDestroyState` a state,
  `asterDestroyLibrary` a library; each exactly once.

## Quick start

A complete runnable host lives in `examples/engine_host.cpp` (built as
`aster_host_example.exe`): a `Transform` module, a script attached to an object, the frame loop
and the Inspector field dump. The example below is the reduced version.

```c
#include "script/aster_abi.h"

#include <stdio.h>
#include <string.h>

static int setProperty(void* user, const char* name, float value, char* error, size_t size) {
    printf("set %s = %f\n", name, value);
    return 1;
}

static int getProperty(void* user, const char* name, float* value, char* error, size_t size) {
    *value = 0;
    return 1;
}

static void logMessage(void* user, int level, const char* message, const char* source, size_t line) {
    printf("[%s] %s (%s:%zu)\n", level == ASTER_ERROR ? "error" : "log", message, source, line);
}

int main(void) {
    char error[512] = {};
    AsterLibrary* library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
    if (!library) { printf("%s\n", error); return 1; }

    const char* source = "expose float speed = 2;\n"
                         "on_start { speed = speed * 2; log(\"speed \" + speed); }\n";
    AsterCompiledProgram* program = asterCompile(library, source, "hello.ascript", NULL, error, sizeof(error));
    if (!program) { printf("%s\n", error); asterDestroyLibrary(library); return 1; }

    AsterRuntimeState* state = asterCreateState();
    asterInitializeFields(program, state, error, sizeof(error));
    asterSetVariable(state, "speed", 3);

    AsterHost host = {};
    host.set_property = setProperty;
    host.get_property = getProperty;
    host.log = logMessage;
    if (!asterExecute(&host, library, program, state, ASTER_PHASE_START, 0, 0, error, sizeof(error)))
        printf("%s\n", error);

    asterDestroyState(state);
    asterFreeProgram(program);
    asterDestroyLibrary(library);
    return 0;
}
```

## Loading the language

Two ways, depending on the deployment:

- **Link it**: link `aster_core` and `#include "script/aster_abi.h"`. This is what the CLI and the
  tests do.
- **Load it at runtime**: open `aster.dll` (`LoadLibrary`, `dlopen`, `SDL_LoadObject`, ...),
  resolve `asterAbiVersion` **first**, compare it with `ASTER_ABI_VERSION`, and only then resolve
  the rest. A toolchain folder may hold several language versions; a host picks one.

Keep the library loaded for as long as any program or state from it exists.

## Library

```c
uint32_t asterAbiVersion(void);
AsterLibrary* asterCreateLibrary(uint32_t callerAbiVersion, char* error, size_t errorSize);
void asterDestroyLibrary(AsterLibrary* library);
```

`asterAbiVersion` is the handshake: a loader calls it first (after resolving it from the library)
and refuses a library whose version differs from the one it was built for. `asterCreateLibrary`
checks the caller's version too and returns `NULL` with both versions in `error` on a mismatch.

## Programs

```c
AsterCompiledProgram* asterCompile(AsterLibrary* library, const char* source, const char* path,
                                   const AsterHostModules* modules, char* error, size_t errorSize);
void asterFreeProgram(AsterCompiledProgram* program);
```

`path` names the script in diagnostics and need not exist. `modules` may be `NULL` for a pure
language (no host modules). The error buffer gets the first compile error's message.

## States and fields

```c
AsterRuntimeState* asterCreateState(void);
void asterDestroyState(AsterRuntimeState* state);

int asterInitializeFields(const AsterCompiledProgram* program, AsterRuntimeState* state,
                          char* error, size_t errorSize);

int asterSetVariable(AsterRuntimeState* state, const char* name, float value);
int asterSetObjectReference(AsterRuntimeState* state, const char* name, const char* persistentId);
int asterSetClipReference(AsterRuntimeState* state, const char* name, const char* asset);
int asterSetText(AsterRuntimeState* state, const char* name, const char* text); // an exposed string (ABI 4)
size_t asterGetText(const AsterRuntimeState* state, const char* name, char* text, size_t size);

int asterGetVariable(const AsterRuntimeState* state, const char* name, float* value);
int asterGetObjectReference(const AsterRuntimeState* state, const char* name, const char** value);
int asterGetClipReference(const AsterRuntimeState* state, const char* name, const char** value);
size_t asterObjectReferences(const AsterRuntimeState* state, const char** names,
                             const char** values, size_t capacity);
```

A `bool` field (type 4 in `AsterFieldInfo`) is a number to the host: set it with `asterSetVariable`, 1
or 0, and its default is in `defaultValue`. Hosts built before 0.4.0 do not know the type.

`asterInitializeFields` sets each exposed field's default on the state; call it before overriding
values with the `asterSet*` functions. The `asterGet*` functions read them back (the strings are
owned by the state), and `asterObjectReferences` lists every object reference by index.

## Execution

```c
int asterExecute(const AsterHost* host, AsterLibrary* library, const AsterCompiledProgram* program,
                 AsterRuntimeState* state, int phase, float argument, float extra,
                 char* error, size_t errorSize);
int asterUpdateStates(const AsterHost* host, AsterLibrary* library, const AsterCompiledProgram* program,
                      AsterRuntimeState* state, float deltaTime, char* error, size_t errorSize);
void asterAdvanceTimers(AsterRuntimeState* state, float deltaTime);
float asterStateTime(const AsterRuntimeState* state);
int asterHasCallback(const AsterCompiledProgram* program, int phase);
```

- `asterExecute` runs one callback phase. Phases: `ASTER_PHASE_START`, `ASTER_PHASE_UPDATE`,
  `ASTER_PHASE_ENTER`, `ASTER_PHASE_EXIT`, `ASTER_PHASE_EVENT`. For update, `argument` is the
  delta time; for event, `argument` and `extra` are the marker's two values.
- `asterUpdateStates` runs the animation state machine once, after update. Call it per frame if
  the script has states.
- `asterAdvanceTimers` ages named timers: call it once per frame before the callbacks.
- `asterStateTime` is the seconds spent in the current state (a host exposes it as a property).
- `asterHasCallback` tells whether a program has code for a phase (markers, trigger checks).

## Triggers and cross-script access

```c
int asterDispatchTriggerBoundary(const AsterHost* host, const AsterCompiledProgram* program,
                                 AsterRuntimeState* state, int* wasInside, int inside,
                                 char* error, size_t errorSize);
int asterAccessPublic(const AsterHost* host, AsterLibrary* library, const AsterCompiledProgram* program,
                      AsterRuntimeState* state, const char* member, int access, float* value,
                      float deltaTime, char* error, size_t errorSize);
```

`asterDispatchTriggerBoundary` runs `on_enter` / `on_exit` when the object crosses a trigger
boundary, updating `wasInside` in place. `asterAccessPublic` reads, writes or calls a public
member of another script's state (`ASTER_ACCESS_READ`, `_WRITE`, `_CALL`, `_RESOLVE`).

## The entry point

```c
int asterHasEntry(const AsterCompiledProgram* program);
int asterCallEntry(const AsterHost* host, AsterLibrary* library,
                   const AsterCompiledProgram* program, AsterRuntimeState* state,
                   const char* const* arguments, size_t count, char* error, size_t errorSize);
```

A script may declare `public entry() { ... }` or `public entry(group args) { ... }` - the
command line's `main`. `asterHasEntry` says whether it does; `asterCallEntry` runs it with the
arguments as a group of strings. The CLI calls it instead of the start phase, then keeps running
update frames. A host that does not care simply never calls it.

## Introspection (editor tools)

```c
size_t asterExposedFields(const AsterCompiledProgram* program, AsterFieldInfo* out, size_t capacity);
size_t asterClipSlots(const AsterCompiledProgram* program, AsterClipSlotInfo* out, size_t capacity);
size_t asterStates(const AsterCompiledProgram* program, AsterStateInfo* out, size_t capacity);
size_t asterTransitions(const AsterCompiledProgram* program, AsterTransitionInfo* out, size_t capacity);
size_t asterAssignments(const AsterCompiledProgram* program, AsterAssignmentInfo* out, size_t capacity);
size_t asterConditions(const AsterCompiledProgram* program, AsterConditionInfo* out, size_t capacity);
size_t asterModules(const AsterCompiledProgram* program, const char** names, size_t capacity);
const char* asterSource(const AsterCompiledProgram* program);
void asterBlockEnds(const AsterCompiledProgram* program, size_t* start, size_t* update);
```

Every list function follows the same pattern: call it with `out == NULL` and `capacity == 0` to
get the count, then again with a buffer. This is what an editor's Animation Graph or script panel
uses: exposed fields, states and transitions with their source spans, assignments with their
expressions and enclosing conditions, included modules, the source text, and where new statements
can be inserted before the closing brace of `on_start` / `on_update`.

```c
AsterFieldInfo fields[16];
const size_t count = asterExposedFields(program, fields, 16);
for (size_t i = 0; i < count; ++i)
    printf("%s (type %d, default %f)\n", fields[i].name, fields[i].type, fields[i].defaultValue);

size_t start = 0, update = 0;
asterBlockEnds(program, &start, &update);   // offsets before the closing braces
```

## A module table example

The host decides what `include Camera;` means - here, everything is accepted:

```c
static const char* names[] = {"Camera", "Animation", "Ui"};
static const char* slots[] = {"idle", "walk", "run"};

static int moduleProperty(void* user, const char* module, const char* property, int write,
                          char* error, size_t size) {
    if (strcmp(module, "Camera") == 0) return 1;           // Camera.anything: allowed
    snprintf(error, size, "Unknown property '%s.%s'.", module, property);
    return 0;                                             // refused, with a message
}

AsterHostModules modules = {};
modules.names = names;
modules.nameCount = 3;
modules.clipSlots = slots;
modules.clipSlotCount = 3;
modules.property = moduleProperty;
```

## The host table

Filled per execute call, so each script instance carries its own bindings:

```c
typedef struct AsterHost {
    void* user;
    int (*set_property)(void*, const char* name, float value, char* error, size_t errorSize);
    int (*get_property)(void*, const char* name, float* value, char* error, size_t errorSize);
    int (*set_object)(void*, const char* name, const char* persistentId, char* error, size_t errorSize);
    int (*set_clip)(void*, const char* field, const char* property, float value, char* error, size_t errorSize);
    int (*get_clip)(void*, const char* field, const char* property, float* value, char* error, size_t errorSize);
    int (*enter_state)(void*, const char* state, const char* clip, float fade, char* error, size_t errorSize);
    int (*access_script)(void*, const char* script, const char* member, const char* target,
                         int access, float* value, float delta, char* error, size_t errorSize);
    void (*log)(void*, int level, const char* message, const char* source, size_t line);
} AsterHost;
```

| Callback | Called for |
| --- | --- |
| `set_property` / `get_property` | `Module.property` reads and writes |
| `set_object` | assigning an object id to a module property (`Camera.target = player;`) |
| `set_clip` / `get_clip` | clip field properties: `weight`, `fade`, `rate`, `time`, `loop`, `sync` (and `length` on read) |
| `enter_state` | the state machine entered a state (fade its clip in, the others out) |
| `access_script` | imported members of another script (`include health as hp; hp.heal();`) |
| `log` | `log` / `warning` / `error` statements (levels `ASTER_LOG`, `ASTER_WARNING`, `ASTER_ERROR`) |
| `call` | host functions: `Module.function(args)` |

### Host functions

`call` receives the module and function names, the arguments as `AsterValue`s, and fills the
result:

```c
typedef struct AsterValue {
    int kind;          // ASTER_VALUE_NUMBER (0) or ASTER_VALUE_TEXT (1)
    float number;
    const char* text;  // only valid during the call; the language copies it
} AsterValue;

static int callHost(void* user, const char* module, const char* function,
                    const AsterValue* args, size_t count, AsterValue* result,
                    char* error, size_t errorSize) {
    if (strcmp(module, "io") != 0 || strcmp(function, "println") != 0) return 0;
    printf("%s\n", count && args[0].kind == ASTER_VALUE_TEXT ? args[0].text : "");
    result->kind = ASTER_VALUE_NUMBER;
    result->number = 0;
    return 1;
}
```

Only numbers, strings and object references cross; a vector, group or class instance is a
runtime error. The Aster standard library (`src/stdlib/`, the `aster_std` target) implements
`io`, `file`, `os` and `time` this way.

Unset callbacks: a missing `set_property` ignores a write, but a missing `get_property`, `set_clip`
or `get_clip` is a script error when the script reads or writes that value - install the callbacks
for anything the script touches.

## The module table

Passed to `asterCompile` - the host's compile-time surface:

```c
typedef struct AsterHostModules {
    void* user;
    const char* const* names;  size_t nameCount;
    const char* const* clipSlots; size_t clipSlotCount;
    const char* const* pathModules; size_t pathModuleCount;
    int (*property)(void*, const char* module, const char* property, int write,
                    char* error, size_t errorSize);
    int (*clip_property)(void*, const char* field, const char* property, int write,
                         char* error, size_t errorSize);
    int (*named_property)(void*, const char* module, const char* property, int* kind,
                          char* error, size_t errorSize);
    int (*resolve_module)(void*, const char* name, char* source, size_t sourceSize,
                          char* path, size_t pathSize, char* error, size_t errorSize);
    const AsterHostFunction* functions;
    size_t functionCount;
} AsterHostModules;
```

`functions` declares the host functions a script may call, so a typo or a wrong argument count
is a compile error:

```c
typedef struct AsterHostFunction {
    const char* module;   // "io"
    const char* name;     // "println"
    int minArgs, maxArgs;
} AsterHostFunction;
```

A name with a dot, `Class.member`, belongs to a class of the module whose objects the host keeps. Scripts
write `Ui.Text hint = new Ui.Text("Press E"); hint.size = 40; hint.show();`, and the host gets calls:

| Entry | Script | `call` gets | returns |
| --- | --- | --- | --- |
| `{"Ui", "Text.new", 0, 1}` | `new Ui.Text("Press E")` | the values | the object's number |
| `{"Ui", "Text.show", 0, 0}` | `hint.show()` | the number, then the values | a value |
| `{"Ui", "Text.size", ASTER_MEMBER_FIELD, 0}` | `x = hint.size` / `hint.size = 40` | the number / the number and the value | the field |
| `{"Ui", "Text.visible", ASTER_MEMBER_READ_ONLY, 0}` | `hint.visible` | the number | the field |
| `{"Ui", "Title.title", ASTER_MEMBER_OBJECT, 0}` | `Ui.title` | nothing | the number of the one that is always there |

An exposed one (`expose Ui.Text title;`) is a field of type 5 with `defaultText` `"Ui.Text"`. Before the script
starts, `asterSetVariable` with the number of the object that was chosen puts it in; 0 means none, so number
objects from 1.

The numbers are the host's: do not use one again for another object while a script may still hold it. A class
without `new` cannot be created. This needs no new ABI version: an older library ignores such entries.

- `names` - the modules a script may `include` (`Camera`, `Animation`, ...).
- `clipSlots` - Player Locomotion clip slot names (`Animation.walk = walkClip;`).
- `pathModules` - modules whose property names are dotted paths (`Ui.hud.clicked`).
- `property` / `clip_property` - validate a module or clip property; return `1` allowed, `0`
  refused with a message.
- `named_property` - a property written as a bare name: set `kind` to `1` (an exposed object
  field) or `2` (a clip slot) and return `1`; return `0` when it is an ordinary expression.
- `resolve_module` - resolve a dotted include to source text (a static module). Return `0` to
  keep it a runtime script import.

Null callbacks accept everything, and `names` may be empty for a pure language.

## Lifetime, threading and versions

- A program may be shared by many states and threads; it is immutable.
- A state is not thread-safe: one thread at a time per state.
- A host table is read during the execute call only; keep its `user` alive until it returns.
- The ABI is versioned (`ASTER_ABI_VERSION`). Any change to the structures or entry points bumps
  it; a host checks `asterAbiVersion` before calling anything. Keep the surface stable and extend
  the host table with capability flags rather than changing it.
