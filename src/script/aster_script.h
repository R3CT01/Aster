#pragma once

#include <filesystem>
#include <memory>
#include <cstdint>
#include <string>
#include <functional>
#include <vector>
#include <unordered_map>
#include <unordered_set>

enum class AsterLogLevel { Log, Warning, Error };
enum class AsterScriptPhase { Start, Update, Enter, Exit, Marker };
const char* asterCallbackName(AsterScriptPhase phase);
enum class AsterMemberAccess { Resolve, Read, Write, Call };
struct AsterScriptExecution {
    size_t remaining = 100000;
    unsigned depth = 0;
};

struct AsterLogEntry {
    AsterLogLevel level;
    std::string message;
    std::filesystem::path source;
    size_t line = 0;
    std::string objectName;
    uint32_t objectId = 0;
};

struct AsterProgram;
// Clip fields hold a project-relative .anim path (ScriptFieldValue::objectId).
// String fields hold their text the same way.
// HostObject fields are one of the host's own objects (`expose Ui.Text title;`): a scene id in objectId as well.
enum class AsterFieldType { Float, Object, Clip, String, Bool, HostObject }; // the numbers cross the C ABI: add at the end
struct ScriptFieldValue {
    AsterFieldType type = AsterFieldType::Float;
    float number = 0.0f;
    std::string objectId;
    // Still usable after the script changed the field's type: a number and a bool are both numbers
    bool fits(AsterFieldType field) const {
        const auto numeric = [](AsterFieldType t) { return t == AsterFieldType::Float || t == AsterFieldType::Bool; };
        return type == field || (numeric(type) && numeric(field));
    }
};
using ScriptFieldValues = std::unordered_map<std::string, std::unordered_map<std::string, ScriptFieldValue>>;
struct AsterExposedField {
    std::string name;
    AsterFieldType type;
    float defaultValue = 0.0f;
    std::string defaultText; // a string field's default; a HostObject field's class, "Ui.Text"
    bool isPublic = false;   // other scripts can import it
};
// Byte range [begin, end) in the script source (after any UTF-8 BOM).
struct AsterSpan {
    size_t begin = 0, end = 0;
};
// A property assignment as written in the script, for tools such as the Animation Graph.
struct AsterAssignment {
    std::string target;                  // "Animation.walkBlend" (aliases resolved) or "run.weight" (clip field)
    std::string expression;              // the right-hand side as written
    std::vector<std::string> conditions; // enclosing if conditions, outermost first ("not (...)" for else)
    AsterScriptPhase phase = AsterScriptPhase::Start;
    size_t line = 0;
    AsterSpan expressionSpan;            // the right-hand side
    AsterSpan statementSpan;             // "target = expression;"
    std::vector<AsterSpan> conditionSpans; // the if's condition text for each entry of `conditions`
};
// Where tools can insert statements: just before the closing brace of the last on_start / on_update
// block (npos = the script has none).
struct AsterBlockEnds {
    size_t start = std::string::npos, update = std::string::npos;
};
// An animation state (`state Run = run;`): plays one clip field, or the Idle / Walk blend (clip "").
// A Player Locomotion clip set by the script (`Animation.walk = walkClip;`): loaded into that slot
// when Play starts, in place of the one picked under Player Locomotion.
struct AsterClipSlot {
    std::string slot, field;
    size_t line = 0;
};
struct AsterState {
    std::string name, clip;
    size_t line = 0;
    AsterSpan statementSpan;
};
// `transition From -> To when (condition) fade 0.25;` (from "any" = from every other state).
struct AsterTransition {
    std::string from, to, condition;
    float fade = 0.25f;
    size_t line = 0;
    AsterSpan conditionSpan;
    AsterSpan fadeSpan{std::string::npos, std::string::npos}; // the number after fade (npos = not written)
    AsterSpan statementSpan;
    std::string clip;                                         // played once when taken ("" = none)
    AsterSpan clipSpan{std::string::npos, std::string::npos}; // the clip field name after clip (npos = not written)
};
// A class instance created by a script (runtime only): its class and its fields.
struct AsterInstance {
    std::string className;
    std::unordered_map<std::string, float> fields;
    bool constant = false; // a struct held by a const: its fields cannot be written
    std::string hostClass; // "Ui.Text": the host keeps this object, `fields` is empty ("" = a script's own class)
    float hostObject = 0.0f; // ... and the number the host knows it by (0: an exposed field nothing was put in)
};

// A 3D vector value (vec(x, y, z)); stored on the script state's vector heap like instances.
struct AsterVec {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool constant = false; // held by a const: x, y and z cannot be written, whatever name reaches it
};

struct AsterScriptState {
    int currentState = -1;   // index into the program's states (-1 = not entered yet)
    float stateTime = 0.0f;  // seconds in the current state (Animation.stateTime)
    float eventValue = 0.0f; // on_event's first argument, set just before a marker runs
    float eventExtra = 0.0f; // on_event's second argument
    // Instance heap. A value holds index + 1 as a NaN-tagged float (aster_script.cpp), so
    // instances pass, return and alias like any other value.
    std::vector<AsterInstance> instances;
    std::vector<AsterVec> vectors;
    std::vector<std::vector<float>> groups; // group values: a list of any values
    std::unordered_set<uint32_t> constantGroups; // the ones held by a const: they cannot change
    // Interned strings, used the same way (a different NaN tag): equal text is one value.
    std::vector<std::string> strings;
    std::unordered_map<std::string, uint32_t> stringIds;
    std::unordered_map<std::string, float> timers; // named timers: seconds left (timer / timerFinished)
    std::unordered_map<std::string, float> variables;
    std::unordered_map<std::string, float> hostObjects; // objects a module always has ("Ui.objective"), once used
    std::unordered_map<std::string, std::string> objectReferences;
    std::unordered_map<std::string, std::string> clips; // clip field -> .anim asset ("" = unassigned)
    std::vector<float> stack;
};

// A value crossing a host function call: a number, or text (strings and object ids).
struct AsterScriptValue {
    enum class Kind { Number, Text };
    Kind kind = Kind::Number;
    float number = 0.0f;
    std::string text;
};

// A host function a script may call as Module.function(args).
//
// A name with a dot, "Class.member", belongs to a class of the module whose objects the host keeps
// (`Ui.Text hint = new Ui.Text("Press E"); hint.size = 30; hint.show();`):
//   "Text.new"    makes one from the arguments and returns the number the host knows it by
//   "Text.show"   a method: called with that number first, then the arguments
//   "Text.size"   with minArgs kField, a field: called with the number to read it, with the number and a
//                 value to write it. kReadOnly: a field scripts cannot write.
//   "Text.title"  with minArgs kObject, an object the module always has, `Ui.title`: called with nothing,
//                 it returns the object's number
struct AsterFunctionRule {
    static constexpr int kField = -1, kReadOnly = -2, kObject = -3;
    std::string module, name;
    int minArgs = 0, maxArgs = 0;
};

// What the host adds on top of the language: the modules scripts can include and what their
// properties allow. The language core knows nothing about cameras or physics; a host that wants
// modules supplies these rules when compiling (the engine's AsterScript surface is described in
// script/aster_modules.h).
struct AsterModuleRules {
    // Module names the host provides, e.g. "Camera" (a script's `include Camera;`).
    std::vector<std::string> names;
    // Player Locomotion clip slots (`Animation.walk = walkClip;`): the slot names.
    std::vector<std::string> clipSlots;
    // Modules whose property names are dotted paths joined into one property (Ui.hud.clicked).
    std::vector<std::string> pathModules;
    // "Module.property" may be read (write = false) or written? On refusal, `error` is shown to
    // the script author with the line number.
    std::function<bool(const std::string& module, const std::string& property, bool write,
                       std::string& error)> property;
    // A property of an exposed clip field: "run.weight" is ("run", "weight").
    std::function<bool(const std::string& field, const std::string& property, bool write,
                       std::string& error)> clipProperty;
    // A property written as a bare name instead of an expression: kind 1 = an exposed object
    // field (Camera.target = player;), kind 2 = a Player Locomotion clip slot
    // (Animation.walk = walkClip;). Returns false when the property is an ordinary expression.
    std::function<bool(const std::string& module, const std::string& property, int& kind,
                       std::string& error)> namedProperty;
    // Resolves an unquoted, member-less include name to source text (a static module such as an
    // installed package: `include mygame.hud as hud;`). Its declarations are compiled into the
    // including program under the alias's namespace. Without it, such includes stay runtime
    // script imports.
    std::function<bool(const std::string& name, std::string& source, std::string& path,
                       std::string& error)> resolveModule;
    // Host functions a script may call (Module.function with its argument count).
    std::vector<AsterFunctionRule> functions;
};

// What a script can reach in the engine. Module properties are "Module.property" (aliases resolved);
// clip properties are (clip field, property).
struct AsterScriptBindings {
    std::function<bool(const std::string&, float, std::string&)> set;
    std::function<bool(const std::string&, const std::string&, std::string&)> setObject;
    std::function<bool(const std::string&, float&, std::string&)> get;
    std::function<bool(const std::string&, const std::string&, float, std::string&)> setClip;
    std::function<bool(const std::string&, const std::string&, float&, std::string&)> getClip;
    // A state was entered: fade its clip field in (clip "" = the Idle / Walk blend) and the other
    // state clips out, over `fade` seconds.
    std::function<bool(const std::string& state, const std::string& clip, float fade, std::string&)> enterState;
    // A transition with a clip was taken (after its state was entered): play that clip field once on
    // top, fading in over `fade` seconds and out as it ends.
    std::function<bool(const std::string& clip, float fade, std::string&)> playTransitionClip;
    std::function<bool(const std::string& script, const std::string& member, const std::string& objectField,
                       AsterMemberAccess access, float& value,
                       float deltaTime, AsterScriptExecution&, std::vector<AsterLogEntry>&, std::string& error)> accessScript;
    // A host function call: Module.function(args) -> result.
    std::function<bool(const std::string& module, const std::string& function,
                       const std::vector<AsterScriptValue>& args, AsterScriptValue& result,
                       std::string& error)> callHost;
};

class AsterScriptCompiler {
public:
    static bool execute(const AsterProgram& program, AsterScriptState& state, AsterScriptPhase phase,
                        float deltaTime, const AsterScriptBindings& bindings, std::vector<AsterLogEntry>& output);
    static const std::vector<AsterExposedField>& exposedFields(const AsterProgram& program);
    static const std::vector<AsterAssignment>& assignments(const AsterProgram& program);
    static const std::vector<std::string>& modules(const AsterProgram& program); // included module names
    static const std::string& source(const AsterProgram& program);                // as compiled (BOM removed)
    static AsterBlockEnds blockEnds(const AsterProgram& program);
    static bool hasCallback(const AsterProgram& program, AsterScriptPhase phase);
    static bool accessPublic(const AsterProgram& program, AsterScriptState& state, const std::string& member,
                             AsterMemberAccess access, float& value, float deltaTime, const AsterScriptBindings& bindings,
                             AsterScriptExecution& execution, std::vector<AsterLogEntry>& output, std::string& error);
    static bool dispatchTriggerBoundary(const AsterProgram& program, AsterScriptState& state,
                                        bool& wasInside, bool inside, const AsterScriptBindings& bindings,
                                        std::vector<AsterLogEntry>& output);
    // The entry point convention: a function member named `entry`, called by the host with no
    // argument or one group of command line arguments.
    static bool hasEntry(const AsterProgram& program);
    static bool callEntry(const AsterProgram& program, AsterScriptState& state,
                          const std::vector<std::string>& arguments,
                          const AsterScriptBindings& bindings, std::vector<AsterLogEntry>& output,
                          bool& found, std::string& error);
    static const std::vector<AsterState>& states(const AsterProgram& program);
    static const std::vector<AsterTransition>& transitions(const AsterProgram& program);
    static const std::vector<AsterClipSlot>& clipSlots(const AsterProgram& program);
    // Run the state machine once (after on_update): the first state is entered at once; then the first
    // transition from the current state (or any) whose condition holds is taken.
    static bool updateStates(const AsterProgram& program, AsterScriptState& state, float deltaTime,
                             const AsterScriptBindings& bindings, std::vector<AsterLogEntry>& output);
    // Ages the script's named timers by deltaTime: call once per frame before its callbacks.
    static void advanceTimers(AsterScriptState& state, float deltaTime);
    // Compile source text held in memory (diagnostics name `path`).
    static std::shared_ptr<const AsterProgram> compileSource(std::string source, const std::filesystem::path& path,
                                                             std::vector<AsterLogEntry>& output,
                                                             const AsterModuleRules& modules = {});
    static void initializeFields(const AsterProgram& program, AsterScriptState& state);
    // A number, set from outside; for a field like `expose Ui.Text title;` it is the host's number for that object.
    static void setVariable(AsterScriptState& state, const std::string& name, float value);
    // A string variable's text, set and read from outside (the Inspector's exposed string fields).
    static void setText(AsterScriptState& state, const std::string& name, const std::string& text);
    static bool getText(const AsterScriptState& state, const std::string& name, std::string& text);
    using SliderSetter = std::function<bool(const std::string&, float, std::string&)>;
    using ObjectSetter = std::function<bool(const std::string&, const std::string&, std::string&)>;
    static std::shared_ptr<const AsterProgram> compile(const std::filesystem::path& path,
                                                       std::vector<AsterLogEntry>& output,
                                                       const AsterModuleRules& modules = {});
    static bool execute(const AsterProgram& program, AsterScriptState& state, AsterScriptPhase phase,
                        float deltaTime, const SliderSetter& setter, std::vector<AsterLogEntry>& output,
                        const ObjectSetter& objectSetter = {});
    static bool compileFile(const std::filesystem::path& path,
                            std::vector<AsterLogEntry>& output,
                            const AsterModuleRules& modules = {},
                            const SliderSetter& setSlider = {},
                            AsterScriptPhase phase = AsterScriptPhase::Start,
                            float deltaTime = 0.0f,
                            std::unordered_map<std::string, float>* variables = nullptr);
};
