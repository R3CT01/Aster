// Objects the host keeps: a module's classes (`Ui.Text hint = new Ui.Text("Press E");`) and the objects it
// always has (`Ui.title`). Everything a script does to one has to arrive at the host at once.
#include "script/aster_script.h"
#include "script/aster_abi.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// A host with texts, each with words and a size
struct Texts {
    struct Text { std::string words; float size = 20, shown = 0; };
    std::map<int, Text> all{{100, {"Title"}}};
    int made = 0;

    bool call(const std::string& module, const std::string& function, const std::vector<AsterScriptValue>& args,
              AsterScriptValue& result, std::string& error) {
        check(module == "Ui", "wrong module " + module);
        if (function == "Text.new") {
            all[++made] = {args.empty() ? "" : args[0].text};
            result.number = static_cast<float>(made);
            return true;
        }
        if (function == "Title.title") { check(args.empty(), "a shared object got values"); result.number = 100; return true; }
        const auto found = args.empty() ? all.end() : all.find(static_cast<int>(args[0].number));
        if (found == all.end()) { error = "This text was removed."; return false; }
        Text& text = found->second;
        const std::string member = function.substr(function.find('.') + 1);
        const bool write = args.size() == 2;
        if (member == "words") {
            if (write && args[1].kind != AsterScriptValue::Kind::Text) { error = "words needs text."; return false; }
            if (write) text.words = args[1].text;
            result = {AsterScriptValue::Kind::Text, 0, text.words};
        } else if (member == "size") {
            if (write) text.size = args[1].number;
            result.number = text.size;
        } else if (member == "shown") result.number = text.shown;
        else if (member == "show") result.number = text.shown = write ? args[1].number : 1.0f;
        else if (member == "remove") all.erase(found);
        else { error = "no " + function; return false; }
        return true;
    }
};

static AsterModuleRules rules() {
    using Rule = AsterFunctionRule;
    AsterModuleRules rules;
    rules.names = {"Ui", "Other"};
    rules.pathModules = {"Ui"};
    rules.functions = {{"Ui", "beep", 0, 0}, {"Ui", "Text.new", 0, 1}, {"Ui", "Text.words", Rule::kField, 0},
                       {"Ui", "Text.size", Rule::kField, 0}, {"Ui", "Text.shown", Rule::kReadOnly, 0},
                       {"Ui", "Text.show", 0, 1}, {"Ui", "Text.remove", 0, 0},
                       {"Ui", "Title.title", Rule::kObject, 0}, {"Ui", "Title.words", Rule::kField, 0},
                       {"Ui", "Title.size", Rule::kField, 0}, {"Ui", "Title.show", 0, 0}};
    rules.property = [](const std::string& module, const std::string& property, bool, std::string& error) {
        if (property == "lantern") return true;
        error = "Unknown " + module + " property '" + property + "'.";
        return false;
    };
    return rules;
}

static std::string run(const std::string& source, Texts& texts, int updates = 0) {
    std::vector<AsterLogEntry> log;
    const auto program = AsterScriptCompiler::compileSource(source, "ui.ascript", log, rules());
    if (!program) return "compile: " + (log.empty() ? std::string("failed") : log.back().message);
    AsterScriptState state;
    AsterScriptCompiler::initializeFields(*program, state);
    AsterScriptBindings bindings;
    bindings.callHost = [&](const std::string& module, const std::string& function, const std::vector<AsterScriptValue>& args,
                            AsterScriptValue& result, std::string& error) { return texts.call(module, function, args, result, error); };
    bindings.set = [](const std::string&, float, std::string&) { return true; };
    bool ok = AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Start, 0.0f, bindings, log);
    for (int i = 0; ok && i < updates; ++i) ok = AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Update, 0.5f, bindings, log);
    return ok ? "" : log.empty() ? "failed" : log.back().message;
}
static Texts passes(const std::string& source, int updates = 0) {
    Texts texts;
    const std::string error = run(source, texts, updates);
    check(error.empty(), error + "\n  in: " + source);
    return texts;
}
static void fails(const std::string& source, const std::string& expected) {
    Texts texts;
    const std::string error = run(source, texts);
    check(error.find(expected) != std::string::npos, "expected '" + expected + "', got '" + error + "'\n  in: " + source);
}

static int abiCall(void* user, const char* module, const char* function, const AsterValue* args, size_t count,
                   AsterValue* result, char* error, size_t errorSize) {
    static std::string kept;
    std::vector<AsterScriptValue> values;
    for (size_t i = 0; i < count; ++i)
        values.push_back({args[i].kind == ASTER_VALUE_TEXT ? AsterScriptValue::Kind::Text : AsterScriptValue::Kind::Number,
                          args[i].number, args[i].text ? args[i].text : ""});
    AsterScriptValue out;
    std::string why;
    if (!static_cast<Texts*>(user)->call(module, function, values, out, why)) {
        std::snprintf(error, errorSize, "%s", why.c_str());
        return 0;
    }
    kept = out.text;
    *result = {out.kind == AsterScriptValue::Kind::Text ? ASTER_VALUE_TEXT : ASTER_VALUE_NUMBER, out.number, kept.c_str()};
    return 1;
}

static void tests() {
    const std::string ui = "include Ui; ";
    // Made at the top, in a callback, and in a function; each is its own
    Texts t = passes(ui + "Ui.Text hint = new Ui.Text(\"Press E\"); on_start { hint.size = 30; hint.show(); Ui.Text two = new Ui.Text(); two.words = \"Two\"; }");
    check(t.made == 2 && t.all[1].words == "Press E" && t.all[1].size == 30 && t.all[1].shown == 1 && t.all[2].words == "Two" &&
          t.all[2].size == 20 && t.all[2].shown == 0, "texts did not reach the host");
    // Read back, joined, counted with, and with an optional value
    t = passes(ui + "Ui.Text a = new Ui.Text(\"a\"); on_start { a.words = a.words + \"b\" + 3; assert (a.words == \"ab3\"); assert (a.size == 20); assert (a.shown == 0);\n"
               "a.show(0.5); if (a.shown > 0.4 && a.shown < 0.6) { a.size = a.size * 2 + 1; } assert (a.size == 41); }");
    check(t.all[1].words == "ab3" && t.all[1].size == 41, "a text read back wrong");
    // Every frame, and every kind of short assignment
    t = passes(ui + "Ui.Text a = new Ui.Text(); on_update(deltaTime) { a.size += deltaTime; a.size++; a.size -= 0.5; a.words += \"x\"; }", 4);
    check(t.made == 1 && t.all[1].size == 24 && t.all[1].words == "xxxx", "a text changed every frame is wrong");
    // Handed to a function, held under another name, kept in a group, and compared
    t = passes(ui + "float grow(Ui.Text text, float by) { text.size = by; text.show(); return 1; } Ui.Text a = new Ui.Text(); Ui.Text b = new Ui.Text();\n"
               "on_start { grow(a, 50); Ui.Text same = b; same.size = 60; assert (same == b); assert (a != b); }");
    check(t.all[1].size == 50 && t.all[1].shown == 1 && t.all[2].size == 60, "a text handed on is not the same text");
    // The one that is always there: never made, always the same, and also known by the module's other name
    t = passes(ui + "on_start { Ui.title.words = \"New\"; Ui.title.size += 5; Ui.title.show(); assert (Ui.title.words == \"New\"); if (Ui.title.size == 25) { Ui.lantern = 1; } }");
    check(t.made == 0 && t.all[100].words == "New" && t.all[100].size == 25 && t.all[100].shown == 1, "the shared object is wrong");
    t = passes("include Ui as screen; screen.Text a = new screen.Text(\"hi\"); const screen.Text c = new screen.Text(\"c\");\n"
               "on_start { screen.title.words = a.words; c.size = 3; }");
    check(t.all[100].words == "hi" && t.all[2].size == 3, "another name for the module broke its objects");
    // The host's errors reach the script, and can be caught
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.remove(); a.size = 1; }", "This text was removed.");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.words = 5; }", "words needs text.");
    passes(ui + "Ui.Text a = new Ui.Text(); on_start { float caught = 0; a.remove(); try { a.show(); } catch (why) { caught = 1; assert (why == \"This text was removed.\"); } assert (caught); }");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.size = vec(1, 2, 3); }", "Only numbers, strings");

    // Mistakes are found before anything runs, and say what there is instead
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.sise = 1; }", "compile: 'Ui.Text' has no 'sise' (words, size, shown).");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.sise += 1; }", "compile: 'Ui.Text' has no 'sise'");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { log(a.sise); }", "compile: 'Ui.Text' has no 'sise'");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.shw(); }", "compile: 'Ui.Text' has no 'shw' to call (show, remove).");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.new(); }", "to call");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.shown = 1; }", "compile: 'Ui.Text.shown' is read-only.");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.shown++; }", "is read-only.");
    fails(ui + "Ui.Text a = new Ui.Text(1, 2); on_start {}", "compile: new Ui.Text takes 0 to 1 value(s).");
    fails(ui + "Ui.Text a = new Ui.Text(); on_start { a.remove(1); }", "compile: a.remove takes 0 value(s).");
    fails(ui + "on_start { Ui.Text.size = 3; }", "make one first");
    fails(ui + "on_start { Ui.Text.show(); }", "make one first");
    fails(ui + "Ui.Title a = new Ui.Title(); on_start {}", "there is one already, Ui.title.");
    fails(ui + "on_start { Ui.title = 3; }", "always stays the same object");
    fails(ui + "on_start { Ui.title.sise = 3; }", "'Ui.Title' has no 'sise'");
    fails(ui + "public class Sign : Ui.Text { } on_start {}", "cannot be a parent class");
    fails(ui + "Ui.Text a = new Ui.Title(); on_start {}", "is not a 'Ui.Text'");
    fails("Ui.Text a = new Ui.Text(); on_start {}", "compile:"); // no include
    fails(ui + "on_start { Ui.wrong = 3; }", "Unknown Ui property 'wrong'.");

    // Exposed: the host puts one in before the script starts
    const auto exposed = [&](const std::string& body, float chosen) {
        std::vector<AsterLogEntry> log;
        const auto program = AsterScriptCompiler::compileSource("include Ui as screen; expose screen.Text sign; " + body, "ui.ascript", log, rules());
        if (!program) return "compile: " + log.back().message;
        const auto& field = AsterScriptCompiler::exposedFields(*program).at(0);
        check(field.name == "sign" && field.type == AsterFieldType::HostObject && field.defaultText == "Ui.Text", "an exposed text is not listed as one");
        AsterScriptState state;
        AsterScriptCompiler::initializeFields(*program, state);
        if (chosen) AsterScriptCompiler::setVariable(state, "sign", chosen);
        AsterScriptCompiler::initializeFields(*program, state); // (again, as when a script is reloaded)
        AsterScriptBindings bindings;
        bindings.callHost = [&](const std::string& module, const std::string& function, const std::vector<AsterScriptValue>& args,
                                AsterScriptValue& result, std::string& error) { return t.call(module, function, args, result, error); };
        const bool ok = AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Start, 0.0f, bindings, log);
        return ok ? std::string() : log.back().message;
    };
    t = Texts{};
    const std::string use = "float big(screen.Text text) { text.size += 10; return text.size; } on_start { assert (sign); assert (big(sign) == 30); sign.words = \"New\"; sign.show();\n"
                            "screen.Text same = sign; assert (same == sign); if (!sign) { sign.size = 1; } }";
    const std::string used = exposed(use, 100);
    check(used.empty() && t.all[100].words == "New" && t.all[100].size == 30 && t.all[100].shown == 1 && t.made == 0,
          "an exposed text did not reach the host: " + used);
    check(exposed("on_start { sign.show(); }", 0) == "No Ui.Text was put in this exposed field.", "an empty field was used");
    check(exposed("on_start { sign.size = 3; }", 0) == "No Ui.Text was put in this exposed field.", "an empty field was set");
    check(exposed("on_start { log(sign.size); }", 0) == "No Ui.Text was put in this exposed field.", "an empty field was read");
    check(exposed("on_start { if (sign && sign.size > 1) { sign.show(); } assert (!sign); }", 0).empty(), "an empty field is not false");
    check(exposed("on_start { sign.sise = 3; }", 0).find("compile: 'screen.Text' has no 'sise'") == 0, "a misspelt field of an exposed text");
    fails(ui + "expose Ui.Text a = 3; on_start {}", "is chosen in the editor");
    fails(ui + "expose Ui.Sign a; on_start {}", "There is no 'Ui.Sign' to expose");
    fails(ui + "expose public Ui.Text a; on_start {}", "Only float and bool fields can be public.");
    fails("expose Ui.Text a; on_start {}", "There is no 'Ui.Text' to expose");

    // A script's own classes: short assignments work on them too
    passes("public class Box { float w = 1; int n = 1; const float K = 2; } Box b = new Box(); on_start { b.w += 2; b.w *= 2; b.w++; assert (b.w == 7); b.n += 1.7; assert (b.n == 2);\n"
           "Box c = new Box(); c.w -= 1; assert (c.w == 0); assert (b.w == 7); }");
    fails("public class Box { float w = 1; } Box b = new Box(); on_start { b.h += 2; }", "Unknown field 'Box.h'.");

    // Through the C ABI, as a loaded language library is used
    const AsterHostFunction functions[] = {{"Ui", "Text.new", 0, 1}, {"Ui", "Text.words", ASTER_MEMBER_FIELD, 0},
                                           {"Ui", "Text.show", 0, 1}, {"Ui", "Title.title", ASTER_MEMBER_OBJECT, 0},
                                           {"Ui", "Title.size", ASTER_MEMBER_FIELD, 0}};
    const char* names[] = {"Ui"};
    AsterHostModules modules{};
    modules.names = names;
    modules.nameCount = 1;
    modules.functions = functions;
    modules.functionCount = std::size(functions);
    char error[256] = {};
    AsterLibrary* library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
    AsterCompiledProgram* program = asterCompile(library, "include Ui; Ui.Text a = new Ui.Text(\"abi\"); on_start { a.words = a.words + \"!\"; a.show(); Ui.title.size = 7; }",
                                                 "abi.ascript", &modules, error, sizeof(error));
    check(program, error);
    AsterRuntimeState* state = asterCreateState();
    Texts texts;
    AsterHost host{};
    host.user = &texts;
    host.call = abiCall;
    check(asterInitializeFields(program, state, error, sizeof(error)) &&
          asterExecute(&host, library, program, state, ASTER_PHASE_START, 0, 0, error, sizeof(error)), error);
    check(texts.all[1].words == "abi!" && texts.all[1].shown == 1 && texts.all[100].size == 7, "objects did not cross the ABI");
    asterDestroyState(state);
    asterFreeProgram(program);
    asterDestroyLibrary(library);
}

int main() {
#ifdef _DEBUG
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    try {
        tests();
        std::puts("PASS: host objects");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
