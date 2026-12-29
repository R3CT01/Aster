#pragma once

// The C ABI between the engine (host) and the Aster language library (ASTER_LANGUAGE_PLAN.md, S2).
//
// Handles are opaque, values are floats and plain C strings, and every call that can fail returns
// 0 (or null) with a message in `error`. The ABI is versioned: the host passes the version it was
// built for to asterCreateLibrary, which refuses anything but its own ASTER_ABI_VERSION. Keep this
// surface small - compile, execute, free, and the host tables - so language features never have to
// cross it.

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ASTER_ABI_VERSION 4u

#if defined(_WIN32) && defined(ASTER_SHARED_BUILD)
#define ASTER_API __declspec(dllexport)
#elif defined(__GNUC__)
#define ASTER_API __attribute__((visibility("default")))
#else
#define ASTER_API
#endif

typedef struct AsterLibrary AsterLibrary;
typedef struct AsterCompiledProgram AsterCompiledProgram;
typedef struct AsterRuntimeState AsterRuntimeState;

// A value crossing a host function call: a number, or text (strings and object ids). `text` is
// NUL-terminated and only valid during the call - the language copies it before returning.
typedef struct AsterValue {
    int kind; // ASTER_VALUE_NUMBER or ASTER_VALUE_TEXT
    float number;
    const char* text;
} AsterValue;
enum { ASTER_VALUE_NUMBER = 0, ASTER_VALUE_TEXT = 1 };

// A host function a script may call as Module.function(args). A name with a dot, "Class.member", is part of
// a class whose objects the host keeps: "Text.new" makes one and returns its number, and every other member
// is called with that number first. A field ("Text.size") says so in minArgs: called with the number alone
// it is read, with a value after it, written. ASTER_MEMBER_OBJECT is an object the module always has.
typedef struct AsterHostFunction {
    const char* module;
    const char* name;
    int minArgs, maxArgs;
} AsterHostFunction;
enum { ASTER_MEMBER_FIELD = -1, ASTER_MEMBER_READ_ONLY = -2, ASTER_MEMBER_OBJECT = -3 };

// What the engine can do for a script (the C form of AsterScriptBindings).
typedef struct AsterHost {
    void* user; // passed back to every callback
    int (*set_property)(void* user, const char* name, float value, char* error, size_t errorSize);
    int (*get_property)(void* user, const char* name, float* value, char* error, size_t errorSize);
    int (*set_object)(void* user, const char* name, const char* persistentId, char* error, size_t errorSize);
    int (*set_clip)(void* user, const char* field, const char* property, float value, char* error, size_t errorSize);
    int (*get_clip)(void* user, const char* field, const char* property, float* value, char* error, size_t errorSize);
    int (*enter_state)(void* user, const char* state, const char* clip, float fade, char* error, size_t errorSize);
    int (*access_script)(void* user, const char* script, const char* member, const char* target,
                         int access, float* value, float delta, char* error, size_t errorSize);
    void (*log)(void* user, int level, const char* message, const char* source, size_t line);
    // A host function call (Module.function(args)). Fills `result` and returns 1 on success.
    int (*call)(void* user, const char* module, const char* function, const AsterValue* args,
                size_t count, AsterValue* result, char* error, size_t errorSize);
    // A transition with a clip was taken (after enter_state for its target): play that clip field
    // once on top, fading in over `fade` seconds and out as it ends. ABI 3.
    int (*play_transition_clip)(void* user, const char* clip, float fade, char* error, size_t errorSize);
} AsterHost;

// The host's module surface, needed at compile time (the C form of AsterModuleRules). Null
// callbacks accept everything; names may be empty for a pure language with no host modules.
typedef struct AsterHostModules {
    void* user;
    const char* const* names;
    size_t nameCount;
    const char* const* clipSlots;
    size_t clipSlotCount;
    const char* const* pathModules; // modules whose property names are dotted paths (Ui)
    size_t pathModuleCount;
    int (*property)(void* user, const char* module, const char* property, int write,
                    char* error, size_t errorSize);
    int (*clip_property)(void* user, const char* field, const char* property, int write,
                         char* error, size_t errorSize);
    // A property written as a bare name: kind 1 = object field, kind 2 = clip slot. Returns 1
    // when it is one; an error message may be set when it is refused.
    int (*named_property)(void* user, const char* module, const char* property, int* kind,
                          char* error, size_t errorSize);
    // Resolves an unquoted include name to source text (a static module such as a package).
    // Writes NUL-terminated text into the buffers; null keeps such includes as runtime imports.
    int (*resolve_module)(void* user, const char* name, char* source, size_t sourceSize,
                          char* path, size_t pathSize, char* error, size_t errorSize);
    // Host functions scripts may call, with their argument counts.
    const AsterHostFunction* functions;
    size_t functionCount;
} AsterHostModules;

// Callback phases (matches AsterScriptPhase). For ASTER_PHASE_UPDATE `argument` is deltaTime; for
// ASTER_PHASE_EVENT it is the marker's first value and `extra` its second.
enum {
    ASTER_PHASE_START = 0,
    ASTER_PHASE_UPDATE = 1,
    ASTER_PHASE_ENTER = 2,
    ASTER_PHASE_EXIT = 3,
    ASTER_PHASE_EVENT = 4
};

// Member access for access_script (matches AsterMemberAccess).
enum {
    ASTER_ACCESS_RESOLVE = 0,
    ASTER_ACCESS_READ = 1,
    ASTER_ACCESS_WRITE = 2,
    ASTER_ACCESS_CALL = 3
};

// Log levels (matches AsterLogLevel).
enum { ASTER_LOG = 0, ASTER_WARNING = 1, ASTER_ERROR = 2 };

// The ABI version this language library implements. A loader calls this before anything else.
ASTER_API uint32_t asterAbiVersion(void);

// Creates a language library. `callerAbiVersion` is the version the host was built against; a
// mismatch is refused with both versions in `error`. The host table is passed per call (each
// script instance has its own callbacks), except by the standalone tools.
ASTER_API AsterLibrary* asterCreateLibrary(uint32_t callerAbiVersion, char* error, size_t errorSize);
ASTER_API void asterDestroyLibrary(AsterLibrary* library);

// Compiles source text. `path` names the script in diagnostics (it need not exist). `modules` may
// be null (a pure language). The program is immutable and can be shared by states.
ASTER_API AsterCompiledProgram* asterCompile(AsterLibrary* library, const char* source, const char* path,
                                   const AsterHostModules* modules, char* error, size_t errorSize);
ASTER_API void asterFreeProgram(AsterCompiledProgram* program);

ASTER_API AsterRuntimeState* asterCreateState(void);
ASTER_API void asterDestroyState(AsterRuntimeState* state);

// Sets the defaults of the program's exposed fields on the state (before the host overrides them).
ASTER_API int asterInitializeFields(const AsterCompiledProgram* program, AsterRuntimeState* state,
                          char* error, size_t errorSize);
// Host-side values for an exposed field: a number (for one of the host's own objects, `expose Ui.Text title;`,
// the number the host knows it by, never 0), text (ABI 4), a scene object id, or a clip asset path.
ASTER_API int asterSetVariable(AsterRuntimeState* state, const char* name, float value);
ASTER_API int asterSetText(AsterRuntimeState* state, const char* name, const char* text);
ASTER_API int asterSetObjectReference(AsterRuntimeState* state, const char* name, const char* persistentId);
ASTER_API int asterSetClipReference(AsterRuntimeState* state, const char* name, const char* asset);
// ... and reading them back (the Inspector shows them). The string is owned by the state.
ASTER_API int asterGetVariable(const AsterRuntimeState* state, const char* name, float* value);
// The text is copied out: returns its length (0 when `name` is not a string), writing up to size - 1 bytes.
ASTER_API size_t asterGetText(const AsterRuntimeState* state, const char* name, char* text, size_t size);
ASTER_API int asterGetObjectReference(const AsterRuntimeState* state, const char* name, const char** value);
ASTER_API int asterGetClipReference(const AsterRuntimeState* state, const char* name, const char** value);
// Every object reference, by index (0..count): names[i] / values[i] for i < capacity.
ASTER_API size_t asterObjectReferences(const AsterRuntimeState* state, const char** names,
                              const char** values, size_t capacity);

// Runs one callback phase with this instance's host callbacks. Returns 1 on success.
ASTER_API int asterExecute(const AsterHost* host, AsterLibrary* library, const AsterCompiledProgram* program,
                 AsterRuntimeState* state, int phase, float argument, float extra,
                 char* error, size_t errorSize);
// Runs the animation state machine once (after an update), like the game loop does.
ASTER_API int asterUpdateStates(const AsterHost* host, AsterLibrary* library, const AsterCompiledProgram* program,
                      AsterRuntimeState* state, float deltaTime, char* error, size_t errorSize);
// Ages the state's named timers; call once per frame before its callbacks.
ASTER_API void asterAdvanceTimers(AsterRuntimeState* state, float deltaTime);
// Seconds in the script's current animation state (the host reads it as a property).
ASTER_API float asterStateTime(const AsterRuntimeState* state);
// Whether a program has a callback for a phase (the ghost trigger check, marker dispatch).
ASTER_API int asterHasCallback(const AsterCompiledProgram* program, int phase);
// The object entered or left a trigger: runs on_enter / on_exit (wasInside is updated in place).
ASTER_API int asterDispatchTriggerBoundary(const AsterHost* host, const AsterCompiledProgram* program,
                                 AsterRuntimeState* state, int* wasInside, int inside,
                                 char* error, size_t errorSize);

// Reads, writes or calls a public member of the state (cross-script access).
ASTER_API int asterAccessPublic(const AsterHost* host, AsterLibrary* library, const AsterCompiledProgram* program,
                      AsterRuntimeState* state, const char* member, int access, float* value,
                      float deltaTime, char* error, size_t errorSize);

// The entry point convention: a script may declare `entry() { ... }` or
// `entry(group args) { ... }` (the command line's main). hasEntry says whether it does;
// callEntry runs it with the arguments. Returns 1 when it ran.
ASTER_API int asterHasEntry(const AsterCompiledProgram* program);
ASTER_API int asterCallEntry(const AsterHost* host, AsterLibrary* library,
                             const AsterCompiledProgram* program, AsterRuntimeState* state,
                             const char* const* arguments, size_t count,
                             char* error, size_t errorSize);

// A program's exposed fields and clip slots, for the Inspector. Call with null to get the count;
// the strings belong to the program. `type` is 0 float, 1 object, 2 clip,
// 3 string, 4 bool (a number: 1 or 0), 5 an object of the host's class in defaultText ("Ui.Text").
typedef struct AsterFieldInfo {
    const char* name;
    int type;
    float defaultValue;
    const char* defaultText; // a string field's default, or type 5's class ("" for the others); ABI 4
} AsterFieldInfo;
typedef struct AsterClipSlotInfo {
    const char* slot;
    const char* field;
    size_t line;
} AsterClipSlotInfo;
typedef struct AsterStateInfo {
    const char* name;
    const char* clip; // "" = the Idle / Walk blend
    size_t line;
    size_t statementBegin;
    size_t statementEnd;
} AsterStateInfo;
typedef struct AsterTransitionInfo {
    const char* from;
    const char* to;
    const char* condition;
    float fade;
    size_t line;
    size_t conditionBegin, conditionEnd;
    size_t fadeBegin, fadeEnd; // SIZE_MAX, SIZE_MAX when no fade was written
    size_t statementBegin, statementEnd;
    const char* clip;          // played once when taken ("" = none); ABI 3
    size_t clipBegin, clipEnd; // SIZE_MAX, SIZE_MAX when no clip was written
} AsterTransitionInfo;
typedef struct AsterAssignmentInfo {
    const char* target;
    const char* expression;
    int phase;
    size_t line;
    size_t expressionBegin, expressionEnd;
    size_t statementBegin, statementEnd;
    size_t conditionStart, conditionCount; // into asterConditions
} AsterAssignmentInfo;
typedef struct AsterConditionInfo {
    const char* text;
    size_t begin, end;
} AsterConditionInfo;
ASTER_API size_t asterExposedFields(const AsterCompiledProgram* program, AsterFieldInfo* fields, size_t capacity);
ASTER_API size_t asterClipSlots(const AsterCompiledProgram* program, AsterClipSlotInfo* slots, size_t capacity);
ASTER_API size_t asterStates(const AsterCompiledProgram* program, AsterStateInfo* states, size_t capacity);
ASTER_API size_t asterTransitions(const AsterCompiledProgram* program, AsterTransitionInfo* out, size_t capacity);
ASTER_API size_t asterAssignments(const AsterCompiledProgram* program, AsterAssignmentInfo* out, size_t capacity);
ASTER_API size_t asterConditions(const AsterCompiledProgram* program, AsterConditionInfo* out, size_t capacity);
// The modules the program included: returns the count, filling names[0..capacity).
ASTER_API size_t asterModules(const AsterCompiledProgram* program, const char** names, size_t capacity);
// The program's source text (owned by the program).
ASTER_API const char* asterSource(const AsterCompiledProgram* program);
// Where tools can insert statements: before the closing brace of on_start / on_update
// (SIZE_MAX = no such block).
ASTER_API void asterBlockEnds(const AsterCompiledProgram* program, size_t* start, size_t* update);

#ifdef __cplusplus
}
#endif
