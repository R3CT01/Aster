// const: a variable only its declaration sets. Every kind of declaration, and every way to try to change one.
#include "script/aster_script.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// Compiles and runs on_start; "" when all its asserts held, else the message.
static std::string run(const std::string& source) {
    std::vector<AsterLogEntry> log;
    const auto program = AsterScriptCompiler::compileSource(source, "const.ascript", log);
    if (!program) return "compile: " + (log.empty() ? std::string("failed") : log.back().message);
    AsterScriptState state;
    AsterScriptCompiler::initializeFields(*program, state);
    if (AsterScriptCompiler::execute(*program, state, AsterScriptPhase::Start, 0.0f, AsterScriptBindings{}, log)) return "";
    return log.empty() ? "failed" : log.back().message;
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
    // Every type, with and without its name
    passes("const LIMIT = 10; const ON = true; on_start { assert (LIMIT == 10); assert (ON); }");
    passes("const float SPEED = 1.5; const int STEPS = 3.9; const bool ON = 7; const string NAME = \"Thomas\"; const vec UP = vec(0, 1, 0);\n"
           "const group KEYS = group(1, 2); on_start { assert (SPEED == 1.5); assert (STEPS == 3); assert (ON == true); assert (NAME.length == 6);\n"
           "assert (UP.y == 1); assert (KEYS.length == 2 && KEYS[1] == 2 && KEYS.contains(1)); }");
    passes("const NAME = \"Thomas\"; const UP = vec(0, 2, 0); const KEYS = group(4, 5); on_start { assert (NAME.length == 6); assert (UP.y == 2);\n"
           "assert (KEYS[0] == 4); }");
    // A calculated value, other constants in it, and one used above its declaration
    passes("const WALK = 1.7; const float RUN = WALK * 2; const FAR = RUN > 3; on_start { assert (RUN == WALK * 2); assert (FAR); }");
    passes("float twice() { return LIMIT * 2; } const LIMIT = 4; on_start { assert (twice() == 8); }");
    passes("int n = 5; const HALF = n / 2; on_start { assert (HALF == 2.5); }");
    // Locals: block scoped, set anew each time; a local or parameter may take a constant's name
    passes("float sum = 0; on_start { for (float i = 0; i < 3; i++) { const float twice = i * 2; sum += twice; } assert (sum == 6);\n"
           "const text = \"ab\"; assert (text.length == 2); const vec v = vec(1, 2, 3); assert (v.z == 3); }");
    passes("const N = 1; float of(float N) { N = N + 1; return N; } on_start { float N = 5; N += 1; assert (N == 6); assert (of(2) == 3); }");
    passes("float a() { const K = 1; return K; } float b() { const K = 2; return K; } on_start { assert (a() + b() == 3); }");
    passes("on_start { float sum = 0; for (const float v in group(1, 2)) { sum += v; } assert (sum == 3); }");
    // In a class, a namespace, and public
    passes("public class Keys { const float Space = 44; const On = true; float last = 0; use() { last = Space; return last; } }\n"
           "Keys keys = new Keys(); on_start { assert (Keys.Space == 44); assert (Keys.On); assert (keys.use() == 44); assert (keys.Space == 44); }");
    passes("public class A { const X = 1; } public class B : A { const X = 2; } B b = new B(); on_start { assert (b.X == 2); }");
    passes("namespace game { const LIVES = 3; public const float SPEED = 2; } on_start { assert (game.LIVES + game.SPEED == 5); }");
    passes("public const LIMIT = 3; public class Door { float width = 1; } const Door door = new Door(); on_start { door.width = LIMIT; assert (door.width == 3); }");

    // Every way to change one
    const std::string no = "is a constant and cannot be changed";
    for (const char* change : {"X = 2;", "X += 1;", "X -= 1;", "X *= 2;", "X /= 2;", "X++;", "X--;"}) {
        fails(std::string("const X = 1; on_start { ") + change + " }", "compile: 'X' " + no);
        fails(std::string("on_start { const float X = 1; if (X) { ") + change + " } }", "compile: 'X' " + no);
        fails(std::string("float set() { ") + change + " } const X = 1; on_start { set(); }", "X"); // above its declaration
        fails(std::string("public class K { const X = 1; set() { ") + change + " } }", "compile: 'X' " + no);
        fails(std::string("public class K { const X = 1; } on_start { K.") + change + " }", "compile: 'K.X' " + no);
        fails(std::string("public class K { const X = 1; } K k = new K(); on_start { k.") + change + " }", "compile: 'k.X' " + no);
        fails(std::string("public class K { const X = 1; set() { this.") + change + " } }", "compile: 'this.X' " + no);
        fails(std::string("namespace n { const X = 1; } on_start { n.") + change + " }", "compile: 'n.X' " + no);
    }
    fails("public class K { set() { K.X = 2; } const X = 1; } on_start { K.set(); }", no);
    fails("public class A { const X = 1; } public class B : A { set() { X = 2; } }", "compile: 'X' " + no);
    fails("on_start { for (const float v in group(1, 2)) { v = 3; } }", "compile: 'v' " + no);
    fails("const string S = \"a\"; on_start { S = \"b\"; }", "compile: 'S' " + no);
    fails("public class D { float w = 1; } const D d = new D(); on_start { d = new D(); }", "compile: 'd' " + no);
    // What it holds: a vector, a group and a struct, also through another name
    fails("const UP = vec(0, 1, 0); on_start { UP.y = 2; }", "compile: 'UP.y' " + no);
    fails("const UP = vec(0, 1, 0); on_start { vec v = UP; v.y = 2; }", "vector " + no);
    fails("const G = group(1); on_start { G[0] = 2; }", "compile: 'G' " + no);
    for (const char* change : {"add(2)", "remove(0)", "insert(0, 2)"}) {
        fails(std::string("const G = group(1); on_start { G.") + change + "; }", "compile: 'G' " + no);
        fails(std::string("const G = group(1); on_start { group h = G; h.") + change + "; }", "group " + no);
    }
    fails("const G = group(1); float set(group g) { g[0] = 2; } on_start { set(G); }", "group " + no);
    fails("struct P { float x = 1; } const P p = new P(); on_start { p.x = 2; }", "compile: 'p.x' " + no);
    fails("struct P { float x = 1; set() { x = 2; } } const P p = new P(); on_start { p.set(); }", "constant");
    // ... while the variable it was made from, and a copy, stay free
    passes("vec v = vec(1, 1, 1); const vec START = v; on_start { v.x = 5; assert (START.x == 1); vec w = START + v; w.x = 9; assert (w.x == 9); }");
    passes("group g = group(1); const group START = g; on_start { g.add(2); assert (g.length == 2 && START.length == 1); }");
    passes("struct P { float x = 1; } P a = new P(); const P START = a; on_start { a.x = 5; P b = START; b.x = 7; assert (START.x == 1 && b.x == 7); }");

    // Mistakes in the declaration
    fails("const X;", "compile: A constant needs a value");
    fails("const float X;", "compile: A constant needs a value");
    fails("on_start { const float X; }", "compile: A constant needs a value");
    fails("public class K { const float X; }", "compile: A constant needs a value");
    fails("const X = 1; const X = 2;", "compile: Duplicate");
    fails("const X = 1; float X = 2;", "compile: Duplicate");
    fails("on_start { const X = 1; const X = 2; }", "compile: Duplicate");
    fails("expose const float X = 1;", "compile: An exposed field is set in the Inspector");
    fails("const expose float X = 1;", "compile: An exposed field is set in the Inspector");
    fails("const float go() { return 1; }", "compile: const is for variables");
    fails("const class K { }", "compile: const is for variables");
    fails("public class K { } const k = new K();", "compile: Write the constant's class");
    fails("public class A { const X = 1; } public class B : A { float X = 2; }", "compile: 'X' is const in the parent class");
    fails("public class A { float X = 1; } public class B : A { const X = 2; }", "compile: 'X' is not const in the parent class");

    // Another script reads a public constant, and cannot set it
    std::vector<AsterLogEntry> log;
    const auto program = AsterScriptCompiler::compileSource("public const LIMIT = 10; const HIDDEN = 1;", "const.ascript", log);
    check(program != nullptr, "public const compiles");
    AsterScriptState state;
    state.variables["LIMIT"] = 3; // left by an earlier version of the script
    AsterScriptCompiler::initializeFields(*program, state);
    AsterScriptExecution execution;
    float value = 0;
    std::string error;
    const auto access = [&](const char* name, AsterMemberAccess how) {
        error.clear();
        return AsterScriptCompiler::accessPublic(*program, state, name, how, value, 0, {}, execution, log, error);
    };
    check(access("LIMIT", AsterMemberAccess::Read) && value == 10, "another script reads LIMIT");
    value = 4;
    check(!access("LIMIT", AsterMemberAccess::Write) && error.find(no) != std::string::npos, "another script cannot set LIMIT");
    check(access("LIMIT", AsterMemberAccess::Read) && value == 10, "LIMIT stayed");
    check(!access("HIDDEN", AsterMemberAccess::Read), "a constant is private unless it says public");
}

int main() {
#ifdef _DEBUG
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    try {
        tests();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    std::puts("const: ok");
    return 0;
}
