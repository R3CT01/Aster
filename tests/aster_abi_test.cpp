// The Aster C ABI (script/aster_abi.h): the version handshake, the host and module tables, and a
// script compiled and run entirely through the C interface.
#include "script/aster_abi.h"

#include <cstdint>
#ifdef _DEBUG
#include <crtdbg.h>
#endif
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Sink {
    std::string name;
    float value = 0.0f;
    int logs = 0;
    std::string call;              // the last host function, "Module.function"
    std::vector<std::string> callArgs; // its arguments as text, copied during the call
};

static std::string callText;

static int hostCall(void* user, const char* module, const char* function, const AsterValue* args,
                    size_t count, AsterValue* result, char*, size_t) {
    auto& sink = *static_cast<Sink*>(user);
    sink.call = std::string(module) + "." + function;
    sink.callArgs.clear();
    for (size_t i = 0; i < count; ++i) {
        if (args[i].kind == ASTER_VALUE_TEXT && args[i].text) {
            sink.callArgs.emplace_back(args[i].text);
        } else {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%g", args[i].number);
            sink.callArgs.emplace_back(buffer);
        }
    }
    if (sink.call == "Test.greet") {
        callText = "hi " + (sink.callArgs.empty() ? std::string() : sink.callArgs[0]);
        result->kind = ASTER_VALUE_TEXT;
        result->text = callText.c_str();
        return 1;
    }
    result->kind = ASTER_VALUE_NUMBER;
    result->number = 42;
    result->text = nullptr;
    return 1;
}

static int setProperty(void* user, const char* name, float value, char*, size_t) {
    auto& sink = *static_cast<Sink*>(user);
    sink.name = name;
    sink.value = value;
    return 1;
}

static int getProperty(void*, const char*, float* value, char*, size_t) {
    *value = 0.0f;
    return 1;
}

static int checkProperty(void*, const char* module, const char* property, int, char* error, size_t errorSize) {
    if (std::string(module) == "Test" &&
        (std::string(property) == "value" || std::string(property) == "deep.value"))
        return 1;
    std::snprintf(error, errorSize, "%s.%s is not a Test property.", module, property);
    return 0;
}

static std::string assignedObject;

static int namedProperty(void*, const char* module, const char* property, int* kind, char*, size_t) {
    if (std::string(module) == "Test" && std::string(property) == "named") {
        *kind = 1; // an object field
        return 1;
    }
    return 0;
}

static int setObject(void*, const char* name, const char* id, char*, size_t) {
    if (std::string(name) != "Test.named") return 0;
    assignedObject = id;
    return 1;
}

static void logEntry(void* user, int, const char*, const char*, size_t) {
    ++static_cast<Sink*>(user)->logs;
}

static int run() {
    check(asterAbiVersion() == ASTER_ABI_VERSION, "the library reports another ABI version");
    Sink sink;
    AsterHost host{};
    host.user = &sink;
    host.set_property = setProperty;
    host.get_property = getProperty;
    host.log = logEntry;
    host.call = hostCall;

    char error[512] = {};
    check(!asterCreateLibrary(ASTER_ABI_VERSION + 1, error, sizeof(error)) &&
          std::string(error).find("ABI mismatch") != std::string::npos,
          "a different ABI version was accepted");
    AsterLibrary* library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
    check(library, "the matching ABI version was refused");

    const char* names[] = {"Test"};
    const AsterHostFunction testFunctions[] = {{"Test", "add", 2, 2}, {"Test", "greet", 1, 1}};
    AsterHostModules modules{};
    modules.names = names;
    modules.nameCount = 1;
    modules.property = checkProperty;
    modules.functions = testFunctions;
    modules.functionCount = 2;

    const char* source = R"(include Test;
expose float power = 3;
expose clip wave;
on_start { Test.value = 2; }
on_event(value, extra) { Test.value = value + extra; }
)";
    AsterCompiledProgram* program = asterCompile(library, source, "abi_test.ascript", &modules, error, sizeof(error));
    check(program, error);
    AsterRuntimeState* state = asterCreateState();
    check(asterInitializeFields(program, state, error, sizeof(error)), error);

    // Introspection: exposed fields, hasCallback
    AsterFieldInfo fields[4]{};
    const size_t fieldCount = asterExposedFields(program, fields, 4);
    check(fieldCount == 2 && std::string(fields[0].name) == "power" && fields[0].type == 0 &&
          fields[0].defaultValue == 3.0f && std::string(fields[1].name) == "wave" && fields[1].type == 2,
          "exposed fields did not cross the ABI");
    check(asterHasCallback(program, ASTER_PHASE_START) && asterHasCallback(program, ASTER_PHASE_EVENT) &&
          !asterHasCallback(program, ASTER_PHASE_UPDATE), "hasCallback reported the wrong phases");

    float power = 0.0f;
    check(asterGetVariable(state, "power", &power) && power == 3.0f, "an exposed value did not read back");
    check(asterSetVariable(state, "power", 4.0f) && asterGetVariable(state, "power", &power) && power == 4.0f,
          "an exposed value did not write back");

    check(asterExecute(&host, library, program, state, ASTER_PHASE_START, 0, 0, error, sizeof(error)) &&
          sink.name == "Test.value" && sink.value == 2.0f, "the start callback did not reach the host");
    check(asterExecute(&host, library, program, state, ASTER_PHASE_EVENT, 3, 4, error, sizeof(error)) &&
          sink.name == "Test.value" && sink.value == 7.0f, "the event payload did not reach the host");

    // ABI 4: exposed text, with its default, set from outside and handed to a host function
    {
        AsterCompiledProgram* text = asterCompile(library, "include Test;\nexpose string key = \"Q\";\nexpose string empty;\n"
            "string seen = \"\";\non_start { seen = Test.greet(key); Test.value = key.length; key = \"used\"; }\n",
            "text.ascript", &modules, error, sizeof(error));
        check(text, error);
        AsterFieldInfo info[2]{};
        check(asterExposedFields(text, info, 2) == 2 && info[0].type == 3 && std::string(info[0].defaultText) == "Q" &&
              info[1].type == 3 && std::string(info[1].defaultText).empty(), "exposed text did not cross the ABI");
        AsterRuntimeState* values = asterCreateState();
        char shown[16] = {};
        check(asterInitializeFields(text, values, error, sizeof(error)) && asterGetText(values, "key", shown, sizeof(shown)) == 1 &&
              std::string(shown) == "Q", "a text default did not read back");
        check(asterSetText(values, "key", "LeftShift") && asterGetText(values, "key", shown, 5) == 9 &&
              std::string(shown) == "Left", "text set by the host did not read back (cut at the buffer)");
        check(asterExecute(&host, library, text, values, ASTER_PHASE_START, 0, 0, error, sizeof(error)), error);
        check(sink.value == 9.0f && asterGetText(values, "key", shown, sizeof(shown)) == 4 && std::string(shown) == "used",
              "the script did not read or store its text field");
        check(asterGetText(values, "seen", shown, sizeof(shown)) > 0 && std::string(shown).find("Left") != std::string::npos,
              "text did not reach the host function");
        check(asterGetText(values, "missing", shown, sizeof(shown)) == 0 && !shown[0], "a missing text was read");
        asterDestroyState(values);
        asterFreeProgram(text);
        check(!asterCompile(library, "expose string key = 5;", "bad.ascript", nullptr, error, sizeof(error)) &&
              !asterCompile(library, "expose float speed = \"fast\";", "bad.ascript", nullptr, error, sizeof(error)),
              "a default of the wrong type was accepted");
    }

    // A broken script compiles to null, with its message in the error buffer
    check(!asterCompile(library, "on_start { missing = 1 +; }", "bad.ascript", nullptr, error, sizeof(error)) &&
          std::strlen(error) > 0, "a broken script compiled");

    // Timers are advanced by the host
    AsterCompiledProgram* timerProgram = asterCompile(library, R"(on_start { timer("tick", 0.2); }
on_update(deltaTime) { if (timerFinished("tick") == 1) { Test.value = 9; } }
)", "timer.ascript", &modules, error, sizeof(error));
    check(timerProgram, error);
    AsterRuntimeState* timerState = asterCreateState();
    sink.value = 0.0f;
    check(asterExecute(&host, library, timerProgram, timerState, ASTER_PHASE_START, 0, 0, error, sizeof(error)), error);
    asterAdvanceTimers(timerState, 0.3f);
    check(asterExecute(&host, library, timerProgram, timerState, ASTER_PHASE_UPDATE, 0.016f, 0, error, sizeof(error)) &&
          sink.value == 9.0f, "the timer did not fire through the ABI");

    // Path modules (Ui.hud.clicked) and named property assignment (Camera.target = field) cross too
    {
        const char* pathModules[] = {"Test"};
        AsterHostModules rich = modules;
        rich.pathModules = pathModules;
        rich.pathModuleCount = 1;
        rich.named_property = namedProperty;
        AsterCompiledProgram* richProgram = asterCompile(library,
            "include Test;\nexpose object holder;\nfloat x = 0;\n"
            "on_start { Test.deep.value = 2; x = Test.deep.value; Test.named = holder; }\n",
            "rich.ascript", &rich, error, sizeof(error));
        check(richProgram, error);
        AsterRuntimeState* richState = asterCreateState();
        asterSetObjectReference(richState, "holder", "id-b");
        assignedObject.clear();
        host.set_object = setObject;
        check(asterExecute(&host, library, richProgram, richState, ASTER_PHASE_START, 0, 0, error, sizeof(error)) &&
              sink.name == "Test.deep.value" && sink.value == 2.0f && assignedObject == "id-b",
              "path modules or named properties did not cross the ABI");
        asterDestroyState(richState);
        asterFreeProgram(richProgram);
    }

    // Introspection: source, modules, states, transitions, assignments and block ends cross too
    {
        AsterCompiledProgram* info = asterCompile(library,
            "include Test;\nstate Move = locomotion;\nstate Run = locomotion;\n"
            "transition Move -> Run when (Test.value > 1) fade 0.3;\n"
            "on_start { if (Test.value > 0) { Test.value = 2; } }\n",
            "info.ascript", &modules, error, sizeof(error));
        check(info, error);
        check(std::string(asterSource(info)).find("on_start") != std::string::npos,
              "the source did not cross the ABI");
        const char* moduleNames[4] = {};
        check(asterModules(info, moduleNames, 4) == 1 && std::string(moduleNames[0]) == "Test",
              "the modules did not cross the ABI");
        AsterStateInfo stateInfos[4]{};
        check(asterStates(info, stateInfos, 4) == 2 && std::string(stateInfos[0].name) == "Move" &&
              stateInfos[0].statementEnd > stateInfos[0].statementBegin, "the states did not cross the ABI");
        AsterTransitionInfo transitionInfos[2]{};
        check(asterTransitions(info, transitionInfos, 2) == 1 && std::string(transitionInfos[0].from) == "Move" &&
              std::string(transitionInfos[0].to) == "Run" && transitionInfos[0].fade == 0.3f &&
              std::string(transitionInfos[0].condition) == "Test.value > 1",
              "the transitions did not cross the ABI");
        AsterAssignmentInfo assignmentInfos[4]{};
        check(asterAssignments(info, assignmentInfos, 4) == 1 && assignmentInfos[0].conditionCount == 1,
              "the assignments did not cross the ABI");
        AsterConditionInfo conditionInfos[4]{};
        check(asterConditions(info, conditionInfos, 4) == 1 &&
              std::string(conditionInfos[0].text) == "Test.value > 0", "the conditions did not cross the ABI");
        size_t blockStart = 0, blockUpdate = 0;
        asterBlockEnds(info, &blockStart, &blockUpdate);
        check(blockStart != SIZE_MAX && blockUpdate == SIZE_MAX, "the block ends did not cross the ABI");
        asterFreeProgram(info);
    }

    // ABI 3: a transition's clip crosses as info, and taking the transition plays it through the host
    {
        AsterCompiledProgram* clips = asterCompile(library,
            "include Test;\nexpose clip run;\nexpose clip wave;\nstate Move = locomotion;\nstate Run = run;\n"
            "transition Move -> Run when (1 > 0) fade 0.2 clip wave;\n",
            "clips.ascript", &modules, error, sizeof(error));
        check(clips, error);
        AsterTransitionInfo info{};
        check(asterTransitions(clips, &info, 1) == 1 && std::string(info.clip) == "wave" &&
              info.clipEnd - info.clipBegin == 4 && info.fadeBegin != SIZE_MAX, "the transition clip did not cross the ABI");
        static std::vector<std::string> played;
        played.clear();
        AsterHost clipHost = host;
        clipHost.enter_state = [](void*, const char* state, const char*, float, char*, size_t) {
            played.push_back(std::string("enter ") + state);
            return 1;
        };
        clipHost.play_transition_clip = [](void*, const char* clip, float fade, char*, size_t) {
            played.push_back(std::string("clip ") + clip + (fade == 0.2f ? " 0.2" : " ?"));
            return 1;
        };
        AsterRuntimeState* clipState = asterCreateState();
        check(asterUpdateStates(&clipHost, library, clips, clipState, 0, error, sizeof(error)) &&
              asterUpdateStates(&clipHost, library, clips, clipState, 0.1f, error, sizeof(error)), error);
        check(played.size() == 3 && played[0] == "enter Move" && played[1] == "enter Run" && played[2] == "clip wave 0.2",
              "taking a transition did not play its clip after entering the state");
        asterDestroyState(clipState);
        asterFreeProgram(clips);
        // A transition clip must be a clip of its own
        check(!asterCompile(library, "include Test;\nexpose clip run;\nstate Move = locomotion;\nstate Run = run;\n"
                            "transition Move -> Run when (1 > 0) clip run;\n", "bad.ascript", &modules, error, sizeof(error)) &&
              std::string(error).find("plays in state") != std::string::npos, "a state's clip was accepted as a transition clip");
        check(!asterCompile(library, "include Test;\nexpose clip wave;\nstate Move = locomotion;\nstate Run = locomotion;\n"
                            "transition Move -> Run when (1 > 0) clip nope;\n", "bad.ascript", &modules, error, sizeof(error)) &&
              std::string(error).find("not a clip field") != std::string::npos, "an unknown transition clip was accepted");
    }

    // Host functions: Module.function(args) crosses the ABI with numbers and text
    {
        AsterCompiledProgram* calls = asterCompile(library,
            "include Test;\n"
            "on_start { float x = Test.add(2, 3); string s = Test.greet(\"you\"); Test.value = x; }\n",
            "calls.ascript", &modules, error, sizeof(error));
        check(calls, error);
        AsterRuntimeState* callState = asterCreateState();
        check(asterExecute(&host, library, calls, callState, ASTER_PHASE_START, 0, 0, error, sizeof(error)),
              error);
        check(sink.call == "Test.greet" && sink.callArgs.size() == 1 && sink.callArgs[0] == "you" &&
              sink.value == 42.0f, "the host function did not cross the ABI");
        asterDestroyState(callState);
        asterFreeProgram(calls);
    }

    // entry(group args): the command line's main
    {
        check(!asterHasEntry(program), "a script without entry reported one");
        AsterCompiledProgram* entryProgram = asterCompile(library,
            "include Test;\npublic entry(group args) { Test.value = args.length; }\n",
            "entry.ascript", &modules, error, sizeof(error));
        check(entryProgram && asterHasEntry(entryProgram), "entry was not found");
        AsterRuntimeState* entryState = asterCreateState();
        const char* values[] = {"one", "two", "three"};
        check(asterCallEntry(&host, library, entryProgram, entryState, values, 3, error, sizeof(error)) &&
              sink.value == 3.0f, "entry did not receive its group");
        asterDestroyState(entryState);
        asterFreeProgram(entryProgram);
    }

    // Exception handling: try / catch takes errors from its block, from called functions and from
    // the runtime itself; an uncaught one still fails the callback
    {
        AsterCompiledProgram* exceptions = asterCompile(library,
            "include Test;\n"
            "public inner() { throw \"inner\"; }\n"
            "on_start {\n"
            "    float caught = 0;\n"
            "    try { throw \"boom\"; } catch (message) { caught = caught + 1; }\n"
            "    try { inner(); } catch (message) { caught = caught + 1; }\n"
            "    try { float x = 1 / 0; } catch (message) { caught = caught + 1; }\n"
            "    try { } catch (message) { caught = caught + 10; }\n"
            "    Test.value = caught;\n"
            "}\n",
            "exceptions.ascript", &modules, error, sizeof(error));
        check(exceptions, error);
        AsterRuntimeState* exceptionState = asterCreateState();
        sink.value = 0.0f;
        check(asterExecute(&host, library, exceptions, exceptionState, ASTER_PHASE_START, 0, 0, error, sizeof(error)) &&
              sink.value == 3.0f, "try / catch did not take the errors");
        asterDestroyState(exceptionState);
        asterFreeProgram(exceptions);
        AsterCompiledProgram* uncaught = asterCompile(library, "on_start { throw \"uncaught\"; }\n",
                                                      "uncaught.ascript", nullptr, error, sizeof(error));
        check(uncaught, error);
        AsterRuntimeState* uncaughtState = asterCreateState();
        check(!asterExecute(&host, library, uncaught, uncaughtState, ASTER_PHASE_START, 0, 0, error, sizeof(error)) &&
              std::string(error).find("uncaught") != std::string::npos, "an uncaught throw did not fail");
        asterDestroyState(uncaughtState);
        asterFreeProgram(uncaught);
    }

    asterDestroyState(timerState);
    asterFreeProgram(timerProgram);
    asterDestroyState(state);
    asterFreeProgram(program);
    asterDestroyLibrary(library);
    return 0;
}

int main() {
#ifdef _DEBUG
    // A failed check or a debug STL assertion prints instead of opening a dialog (CI has no one
    // to click it).
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
    try {
        return run();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
