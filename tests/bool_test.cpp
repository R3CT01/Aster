// Bools: declarations, exposed fields, bare and negated conditions, and comparisons used as values.
#include "script/aster_abi.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

static AsterLibrary* library = nullptr;

// Compiles and runs on_start; "" when all its asserts held, else the message.
static std::string run(const std::string& source, AsterRuntimeState* state = nullptr) {
    char error[512] = {};
    AsterCompiledProgram* program = asterCompile(library, source.c_str(), "bool.ascript", nullptr, error, sizeof(error));
    if (!program) return std::string("compile: ") + error;
    AsterHost host{};
    AsterRuntimeState* own = state ? nullptr : asterCreateState();
    AsterRuntimeState* used = state ? state : own;
    const bool ok = asterInitializeFields(program, used, error, sizeof(error)) &&
                    asterExecute(&host, library, program, used, ASTER_PHASE_START, 0, 0, error, sizeof(error));
    if (own) asterDestroyState(own);
    asterFreeProgram(program);
    return ok ? "" : *error ? error : "failed";
}

static void passes(const std::string& source) {
    const std::string error = run(source);
    check(error.empty(), error + "\n  in: " + source);
}

static void fails(const std::string& source, const std::string& expected) {
    const std::string error = run(source);
    check(error.find(expected) != std::string::npos, "expected '" + expected + "', got '" + error + "'\n  in: " + source);
}

static void tests() {
    // Declarations: members, locals, parameters, results, class fields, constants
    passes("bool open = true; bool shut; bool sum = 1 + 1 > 1; on_start { assert (open); assert (!shut); assert (sum); }");
    passes("on_start { bool a = 3 > 2; bool b = a && 1 > 2; assert (a); assert (!b); assert (a == true); assert (b == false); }");
    passes("bool near(float d) { return d < 2; } on_start { assert (near(1)); assert (!near(3)); }");
    passes("bool flip(bool on) { return !on; } on_start { assert (flip(false)); assert (!flip(7)); }");
    passes("public class Door { bool open = true; bool locked; use() { open = !open; return open; } }\n"
           "Door door = new Door();\n"
           "on_start { assert (door.open); assert (!door.locked); assert (!door.use()); door.locked = 5; assert (door.locked == true); }");
    passes("const DEBUG = false; on_start { assert (!DEBUG); }");
    passes("namespace game { bool paused = false; } on_start { game.paused = 4; assert (game.paused == true); }");

    // Whatever goes into a bool comes out as true or false
    passes("bool b; on_start { b = 5; assert (b == true); b = 0; assert (b == false); b = 0.25; assert (b == 1); }");
    passes("on_start { bool b = 9; assert (b == true); b = 7; assert (b == true); b += 1; assert (b == true); }");
    passes("bool many() { return 12; } on_start { assert (many() == true); }");

    // Conditions: bare values, !, parentheses, every statement that takes one
    passes("float n = 0; bool go = true; on_start { if (n) { throw \"n is 0\"; } if (!go) { throw \"go\"; } else if (go) { n = 1; } assert (n); }");
    passes("on_start { bool on = true; float n = 0; while (on) { n += 1; on = n < 4; } assert (n == 4); }");
    passes("on_start { float n = 0; bool on = true; for (float i = 0; on; i += 1) { n += 1; on = i < 2; } assert (n == 3); }");
    passes("on_start { bool a = true; bool b = false; assert ((a || b) && !(a && b)); assert (!(1 > 2)); }");
    passes("on_start { bool a = true; switch (a) { case false { throw \"false\"; } case true { } default { throw \"none\"; } } }");

    // && binds tighter than ||, both give 1 or 0 and stop early
    passes("on_start { assert (true || true && false); assert (!(false && true || false)); assert ((5 && 7) == 1); assert ((0 || 3) == 1); }");
    passes("float calls = 0; bool hit() { calls += 1; return true; }\n"
           "on_start { bool a = false && hit(); bool b = true || hit(); assert (calls == 0); assert (!a && b); a = true && hit(); assert (calls == 1); }");

    // Comparisons as values: assignments, arguments, group values, arithmetic, a for step, initializers
    passes("float same(float a) { return a; } on_start { float x = 0; x = 3 > 2; assert (x == 1); assert (same(2 == 2) == 1);\n"
           "group g = group(1 > 2, 2 > 1); assert (g[0] == 0 && g[1] == 1); assert ((3 > 2) + (4 > 2) == 2); }");
    passes("on_start { bool a = true; float n = 0; for (float i = 0; i < 3; a = i > 5 || i < 9 && a) { i += 1; n += 1; assert (a); } assert (n == 3 && a); }");
    passes("float early = 2; bool ready = early > 1 && early < 3; bool late = early > 5 || early > 9; on_start { assert (ready && !late); }");

    // The old spellings
    passes("on_start { float open = 0; open = true; if (open == true && open != 0 || open > 4) { open = 2; } assert (open == 2); assert (!open == 0); }");

    // Mistakes
    fails("on_start { string name = \"\"; if (name) { } }", "not text");
    fails("bool b; on_start { b = \"yes\"; }", "not text");
    fails("on_start { if (vec(1, 2, 3)) { } }", "not text");
    fails("on_start { assert (1 < 2 < 3); }", "Join comparisons");
    fails("on_start { if () { } }", "compile:");
    fails("expose bool on = \"yes\";", "Expected true or false.");
    fails("expose bool on = true; bool on;", "already in use");

    // Exposed: type 4, a default, set by the host as a number, read back as 1 or 0
    char error[512] = {};
    AsterCompiledProgram* program = asterCompile(library,
        "expose bool collide = true;\nexpose bool quiet;\nexpose float speed = 2;\n"
        "public bool ready = false;\non_start { if (collide && !quiet) { speed = 9; } collide = !collide; }\n",
        "fields.ascript", nullptr, error, sizeof(error));
    check(program, error);
    AsterFieldInfo info[3]{};
    check(asterExposedFields(program, info, 3) == 3 && info[0].type == 4 && info[0].defaultValue == 1.0f &&
          info[1].type == 4 && info[1].defaultValue == 0.0f && info[2].type == 0, "exposed bools did not cross the ABI");
    AsterRuntimeState* state = asterCreateState();
    AsterHost host{};
    float value = -1.0f;
    check(asterInitializeFields(program, state, error, sizeof(error)) &&
          asterGetVariable(state, "collide", &value) && value == 1.0f, "a bool default did not read back");
    check(asterExecute(&host, library, program, state, ASTER_PHASE_START, 0, 0, error, sizeof(error)), error);
    check(asterGetVariable(state, "speed", &value) && value == 9.0f && asterGetVariable(state, "collide", &value) &&
          value == 0.0f, "an exposed bool did not work in a condition");
    // Exposed and public: another script can import it; without public it cannot
    const auto access = [&](const char* name, int kind) {
        return asterAccessPublic(&host, library, program, state, name, kind, &value, 0, error, sizeof(error)) == 1;
    };
    check(!access("collide", ASTER_ACCESS_READ) && std::string(error).find("private") != std::string::npos,
          "a field that is not public was imported");
    asterDestroyState(state);
    asterFreeProgram(program);
    program = asterCompile(library, "expose public bool COMBAT_MODE = false;\npublic expose float level = 3;\n"
        "float seen = 0;\non_start { if (COMBAT_MODE) { seen = 1; } }\n", "public.ascript", nullptr, error, sizeof(error));
    check(program, error);
    state = asterCreateState();
    check(asterInitializeFields(program, state, error, sizeof(error)) && access("COMBAT_MODE", ASTER_ACCESS_RESOLVE) &&
          access("COMBAT_MODE", ASTER_ACCESS_READ) && value == 0.0f && access("level", ASTER_ACCESS_READ) && value == 3.0f,
          "a public exposed field was not read from outside");
    asterSetVariable(state, "COMBAT_MODE", 1.0f); // the Inspector's value
    check(access("COMBAT_MODE", ASTER_ACCESS_READ) && value == 1.0f, "an import did not see the Inspector's value");
    asterSetVariable(state, "COMBAT_MODE", 0.0f);
    value = 5.0f;
    check(access("COMBAT_MODE", ASTER_ACCESS_WRITE) && access("COMBAT_MODE", ASTER_ACCESS_READ) && value == 1.0f &&
          !access("COMBAT_MODE", ASTER_ACCESS_CALL), "another script could not set a public bool");
    check(asterExecute(&host, library, program, state, ASTER_PHASE_START, 0, 0, error, sizeof(error)) &&
          asterGetVariable(state, "seen", &value) && value == 1.0f, "the script did not see what another one set");
    asterDestroyState(state);
    asterFreeProgram(program);
    fails("expose public string name = \"x\";", "Only float and bool");
}

int main() {
#ifdef _DEBUG
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
    char error[256] = {};
    library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
    int result = 0;
    try {
        check(library, error);
        tests();
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "%s\n", failure.what());
        result = 1;
    }
    if (library) asterDestroyLibrary(library);
    return result;
}
