// The input package (packages/input), as a script includes it: the keys as fields of the class Input, its
// methods called on the class, and what reaches the host's Keyboard module.
#include "packages/package_roots.h"
#include "script/aster_abi.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

std::filesystem::path packages;
AsterLibrary* library = nullptr;
std::vector<std::string> calls; // "held 44", "bind run Shift"

int resolve(void*, const char* name, char* source, size_t sourceSize, char* path, size_t pathSize, char*, size_t) {
    const std::filesystem::path file = package_roots::resolveModule(name, {}, {packages});
    std::ifstream input(file, std::ios::binary);
    if (file.empty() || !input) return 0;
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    check(text.size() < sourceSize, "the package is too large");
    std::memcpy(source, text.c_str(), text.size() + 1);
    std::snprintf(path, pathSize, "%s", file.string().c_str());
    return 1;
}

int call(void*, const char* module, const char* function, const AsterValue* args, size_t count, AsterValue* result,
         char* error, size_t errorSize) {
    std::string made = function;
    for (size_t i = 0; i < count; ++i)
        made += args[i].kind == ASTER_VALUE_TEXT ? std::string(" ") + args[i].text
                                                 : " " + std::to_string(static_cast<int>(args[i].number));
    calls.push_back(made);
    *result = {};
    if (std::string(module) != "Keyboard") {
        std::snprintf(error, errorSize, "not the keyboard");
        return 0;
    }
    const bool name = std::string(function) == "name";
    result->kind = name ? ASTER_VALUE_TEXT : ASTER_VALUE_NUMBER;
    result->number = made == "held 44" || made == "pressed Q" ? 1.0f : 0.0f;
    result->text = name ? "Space" : nullptr;
    return 1;
}

// Compiles and runs on_start; "" when all its asserts held, else the message.
std::string run(const std::string& source) {
    const char* names[] = {"Keyboard"};
    const AsterHostFunction functions[] = {{"Keyboard", "held", 1, 1}, {"Keyboard", "pressed", 1, 1},
        {"Keyboard", "released", 1, 1}, {"Keyboard", "bind", 2, 2}, {"Keyboard", "name", 1, 1}};
    AsterHostModules modules{};
    modules.names = names;
    modules.nameCount = 1;
    modules.functions = functions;
    modules.functionCount = 5;
    modules.resolve_module = resolve;
    AsterHost host{};
    host.call = call;
    calls.clear();
    char error[512] = {};
    AsterCompiledProgram* program = asterCompile(library, source.c_str(), "input.ascript", &modules, error, sizeof(error));
    if (!program) return std::string("compile: ") + error;
    AsterRuntimeState* state = asterCreateState();
    const bool ok = asterInitializeFields(program, state, error, sizeof(error)) &&
                    asterExecute(&host, library, program, state, ASTER_PHASE_START, 0, 0, error, sizeof(error));
    asterDestroyState(state);
    asterFreeProgram(program);
    return ok ? "" : *error ? error : "failed";
}

void passes(const std::string& source, const std::vector<std::string>& expected = {}) {
    const std::string error = run(source);
    check(error.empty(), error + "\n  in: " + source);
    check(expected.empty() || calls == expected, "the host got " + (calls.empty() ? "nothing" : calls.back()) + "\n  in: " + source);
}

void fails(const std::string& source, const std::string& expected) {
    const std::string error = run(source);
    check(error.find(expected) != std::string::npos, "expected '" + expected + "', got '" + error + "'\n  in: " + source);
}

void tests() {
    passes("include Input; on_start { assert (Input.Space == 44); assert (Input.A == 4); assert (Input.Digit0 == 39);"
           " assert (Input.Command == Input.Windows); assert (Input.Option == Input.Alt); }");
    passes("include Input; on_start { assert (Input.held(Input.Space)); assert (!Input.held(Input.A)); }", {"held 44", "held 4"});
    passes("include Input; float return_ = 0; on_start { if (Input.pressed(\"Q\") && !Input.released(Input.Q)) { return_ = 1; } assert (return_); }"
           "", {"pressed Q", "released 20"});
    passes("include Input; expose string run = \"Shift\"; on_start { Input.bind(\"run\", run); Input.bind(\"jump\", Input.Space); }",
           {"bind run Shift", "bind jump 44"});
    passes("include Input; on_start { assert (Input.name(Input.Space) == \"Space\"); }", {"name 44"});
    // An alias, another spelling, and an instance
    passes("include Input as keys; on_start { assert (keys.held(keys.Space)); }", {"held 44"});
    passes("include input; on_start { assert (input.held(input.Space)); }", {"held 44"});
    passes("include Input; Input keys = new Input(); on_start { assert (keys.held(keys.Space)); assert (keys.Up == 82); }", {"held 44"});
    // From inside a function and an update-style expression
    passes("include Input; public float dodge(float key) { return Input.held(key) + 1; } on_start { assert (dodge(Input.Space) == 2); }");
    fails("include Input; on_start { float a = Input.Spcae; }", "compile: 'Input' has no 'Spcae'");
    fails("include Input; on_start { Input.Space = 3; }", "compile: 'Input.Space' is a constant");
    fails("include Input; on_start { Input.Spcae = 3; }", "compile: 'Input' has no 'Spcae'");
    fails("include Input; on_start { Input.held(); }", "takes 1 argument");
    fails("include Input; on_start { Input.tapped(4); }", "compile: 'Input' has no 'tapped'");

    // The two rules behind it, without the package
    passes("public class K { bool same(float a, float b) { float c = a; return c == b; } one() { return 1; } }"
           " on_start { assert (K.same(3, 3)); assert (!K.same(3, 4)); assert (K.one() == 1); K k = new K(); assert (k.same(2, 2)); }");
    passes("public class K { first() { return K.late; } float late = 6; } on_start { assert (K.first() == 6); K.late = 7; assert (K.first() == 7); }");
    passes("namespace n { public class K { twice(float a) { return a * 2; } } } on_start { assert (n.K.twice(4) == 8); }");
    fails("public class K { float x = 2; get() { return x; } } on_start { float a = K.get(); }", "instance");
}
} // namespace

int main(int argc, char** argv) {
    int result = 0;
    char error[256] = {};
    library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
    try {
        check(argc > 1 && library, "usage: input_package_test <packages folder>");
        packages = argv[1];
        tests();
        std::printf("input package: OK\n");
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "%s\n", failure.what());
        result = 1;
    }
    if (library) asterDestroyLibrary(library);
    return result;
}
