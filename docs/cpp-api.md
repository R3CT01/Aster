# C++ API

For hosts that link the static language (`aster_core`) instead of loading `aster.dll`, the C++
surface in `src/script/aster_script.h` is the same language without the C marshalling. The engine's
tests and tooling use it; the C ABI (`docs/host-api.md`) remains the stable embedding boundary.

`AsterProgram` is opaque: you hold it as `std::shared_ptr<const AsterProgram>` and reach it through
`AsterScriptCompiler`'s static methods.

## Compiling

```cpp
#include "script/aster_script.h"

std::vector<AsterLogEntry> logs;
AsterModuleRules rules;                  // empty = a pure language
std::shared_ptr<const AsterProgram> program =
    AsterScriptCompiler::compile("Scripts/player.ascript", logs, rules);   // reads the file
// or
program = AsterScriptCompiler::compileSource(sourceText, "memory.ascript", logs, rules);
// or compile and run the start phase in one go:
bool ok = AsterScriptCompiler::compileFile("Scripts/player.ascript", logs, rules);
```

| Method | Purpose |
| --- | --- |
| `compile(path, output, modules)` | compile a file |
| `compileSource(source, path, output, modules)` | compile text in memory |
| `compileFile(path, output, modules, setSlider, phase, dt, variables)` | compile and execute in one call |

Each fills `output` with `AsterLogEntry` diagnostics (`level`, `message`, `source`, `line`) and
returns an empty program on failure.

## Running

```cpp
AsterScriptState state;
AsterScriptBindings bindings;
bindings.set = [](const std::string& name, float value, std::string& error) {
    // write the host property; return false with `error` to refuse
    return true;
};
bindings.get = [](const std::string& name, float& value, std::string& error) { value = 0; return true; };
// log / warning / error statements land in the `logs` output vector.

AsterScriptCompiler::initializeFields(*program, state);
bool ok = AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Start, 0.0f, bindings, logs);
ok = AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Update, 1.0f / 60.0f, bindings, logs);
AsterScriptCompiler::advanceTimers(state, 1.0f / 60.0f);
ok = AsterScriptCompiler::updateStates(*program, state, 1.0f / 60.0f, bindings, logs);
```

| Method | Purpose |
| --- | --- |
| `execute(program, state, phase, dt, bindings, output)` | run one callback phase |
| `updateStates(program, state, dt, bindings, output)` | run the state machine once |
| `advanceTimers(state, dt)` | age named timers |
| `initializeFields(program, state)` | set exposed field defaults |
| `hasCallback(program, phase)` | whether a phase has code |
| `dispatchTriggerBoundary(...)` | run `on_enter` / `on_exit` on a trigger crossing |
| `accessPublic(...)` | read / write / call another script's public member |
| `hasEntry(program)` | whether it declares `entry() { }` or `entry(group args) { }` |
| `callEntry(program, state, arguments, bindings, output, found, error)` | run it with the arguments as a group |

There is also a convenience `execute` overload taking lambdas instead of an
`AsterScriptBindings` struct (`SliderSetter`, `ObjectSetter`).

### A complete example

```cpp
#include "script/aster_script.h"

#include <cstdio>
#include <string>
#include <vector>

int main() {
    std::vector<AsterLogEntry> logs;
    AsterModuleRules rules; // a pure language: no host modules
    const char* source =
        "expose float speed = 2;\n"
        "float doubled = 0;\n"
        "on_start { doubled = speed * 2; }\n"
        "on_update(deltaTime) { doubled = doubled + deltaTime; }\n";

    const std::shared_ptr<const AsterProgram> program =
        AsterScriptCompiler::compileSource(source, "embed.ascript", logs, rules);
    if (!program) {
        for (const AsterLogEntry& entry : logs)
            std::printf("%s:%zu: %s\n", entry.source.string().c_str(), entry.line, entry.message.c_str());
        return 1;
    }

    AsterScriptState state;
    AsterScriptCompiler::initializeFields(*program, state);
    AsterScriptBindings bindings; // no host properties: the script only uses its own fields
    if (!AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Start, 0.0f, bindings, logs)) return 1;
    if (!AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Update, 0.5f, bindings, logs)) return 1;

    std::printf("speed=%.1f doubled=%.1f logs=%zu\n", state.variables["speed"], state.variables["doubled"],
                logs.size());
    return 0;
}
```

It prints `speed=2.0 doubled=4.5 logs=0`: `on_start` doubles the speed (2 → 4), then the update adds half a second.

## Introspection

```cpp
const std::vector<AsterExposedField>& fields = AsterScriptCompiler::exposedFields(*program);
const std::vector<AsterAssignment>& writes = AsterScriptCompiler::assignments(*program);
const std::vector<std::string>& modules = AsterScriptCompiler::modules(*program);
const std::string& text = AsterScriptCompiler::source(*program);
AsterBlockEnds ends = AsterScriptCompiler::blockEnds(*program);
const std::vector<AsterState>& states = AsterScriptCompiler::states(*program);
const std::vector<AsterTransition>& transitions = AsterScriptCompiler::transitions(*program);
const std::vector<AsterClipSlot>& slots = AsterScriptCompiler::clipSlots(*program);
```

These return references owned by the program: keep it alive while you use them.

## Host surface

`AsterModuleRules` describes what the host offers at compile time:

| Field | Meaning |
| --- | --- |
| `names` | module names (`Camera`, `Animation`, ...) |
| `clipSlots` | Player Locomotion clip slot names |
| `pathModules` | modules whose property names are dotted paths (`Ui`) |
| `property(module, property, write, error)` | allow or refuse a module property |
| `clipProperty(field, property, write, error)` | allow or refuse a clip field property |
| `namedProperty(module, property, kind, error)` | `kind` 1 = object field, 2 = clip slot |
| `resolveModule(name, source, path, error)` | resolve a dotted include to source text |

`AsterScriptBindings` is the runtime side: `set`, `setObject`, `get`, `setClip`, `getClip`,
`enterState`, `accessScript` - the same callbacks as the C ABI's host table, as
`std::function`s.

Host functions are declared and implemented the same way:

```cpp
AsterModuleRules rules;
rules.functions.push_back({"io", "println", 1, 1});   // Module.function, min/max args

AsterScriptBindings bindings;
bindings.callHost = [](const std::string& module, const std::string& function,
                       const std::vector<AsterScriptValue>& args, AsterScriptValue& result,
                       std::string& error) {
    if (module == "io" && function == "println") {
        std::printf("%s\n", args[0].kind == AsterScriptValue::Kind::Text ? args[0].text.c_str() : "");
        result = AsterScriptValue{};   // the number 0
        return true;
    }
    error = "Unknown host function.";
    return false;
};
```

`AsterScriptValue` carries a number or text (`Kind::Number` / `Kind::Text`); only those cross a
host call. The `aster_std` target (`src/stdlib/`) is a ready-made implementation of `io`, `file`,
`os` and `time` for hosts that want them.

## State and values

`AsterScriptState` holds one running instance: the current state index and time, event values,
the heaps for instances / vectors / groups / interned strings, named timers, variables, object
references, clip assignments and the value stack. Most hosts treat it as opaque and only pass it
back to the compiler methods.

## Related types

- `AsterLogEntry` - one diagnostic (`AsterLogLevel` log / warning / error, message, source, line).
- `AsterSpan` - a byte range in the source.
- `AsterAssignment` - a property write with its expression, conditions, phase, line and spans.
- `AsterState`, `AsterTransition`, `AsterClipSlot` - the state machine as written.
- `AsterExposedField` - name, `AsterFieldType` (float / object / clip) and default.
- `AsterScriptExecution` - the per-call budget for cross-script access.
- `AsterInstance`, `AsterVec` - the value heaps.
