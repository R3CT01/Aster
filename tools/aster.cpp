// aster - the Aster command line (ASTER_LANGUAGE_PLAN.md, S4-S6):
//   aster package install / list / check
//   aster run <file.ascript> [--frames N] [--dt seconds]
//   aster test [folder] [--frames N] [--dt seconds]
//   aster check <file.ascript> [--json]   compile only, report diagnostics (for editors)
#include "packages/package_manager.h"
#include "packages/package_manifest.h"
#include "packages/package_roots.h"
#include "script/aster_abi.h"
#include "stdlib/std.h"
#include "host_modules.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
int usage() {
    std::printf("Usage: aster <command>\n"
                "  package install <file.asterpkg> [--root <folder>]   install a package zip\n"
                "  package build <folder> [--out <file.asterpkg>]       pack a package folder\n"
                "  package list [--root <folder>]                      the installed packages\n"
                "  package check [--root <folder>]                     dependency consistency\n"
                "  run <file.ascript> [arguments...] [--frames N] [--dt seconds]\n"
                "                                                     run a script (N updates, default 0)\n"
                "  test [folder] [--frames N] [--dt seconds]            run every *.test.ascript under it\n"
                "  check <file.ascript> [--json]                        compile only, report diagnostics\n"
                "  version                                            the language ABI version\n"
                "The package root defaults to ./Packages (the project's library folder).\n");
    return 1;
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// ---- The command line host: engine modules are stubs that remember their values ---------------
struct Console {
    std::unordered_map<std::string, float> numbers;       // every Module.property
    std::unordered_map<std::string, std::string> objects; // object field -> scene id
    std::unordered_map<std::string, std::string> clips;   // clip field -> asset
    std::vector<std::filesystem::path> scriptRoots;       // dotted imports: project script folders
    std::vector<std::filesystem::path> packageRoots;      // ... and installed package folders
    aster_std::Host standard;                            // Io, File, Os and Time
    struct Kept { int kind = ASTER_VALUE_NUMBER; float number = 0.0f; std::string text; };
    std::unordered_map<std::string, Kept> textFields;    // "1.size": what a Ui.Text was given
    int texts = 0;
};

int consoleSet(void* user, const char* name, float value, char*, size_t) {
    static_cast<Console*>(user)->numbers[name] = value;
    return 1;
}

int consoleGet(void* user, const char* name, float* value, char*, size_t) {
    const auto& numbers = static_cast<Console*>(user)->numbers;
    const auto found = numbers.find(name);
    *value = found == numbers.end() ? 0.0f : found->second;
    return 1;
}

int consoleSetObject(void* user, const char* name, const char* id, char*, size_t) {
    static_cast<Console*>(user)->objects[name] = id;
    return 1;
}

int consoleSetClip(void* user, const char* field, const char* property, float value, char*, size_t) {
    static_cast<Console*>(user)->numbers[std::string(field) + "." + property] = value;
    return 1;
}

int consoleGetClip(void* user, const char* field, const char* property, float* value, char*, size_t) {
    const auto& numbers = static_cast<Console*>(user)->numbers;
    const auto found = numbers.find(std::string(field) + "." + property);
    *value = found == numbers.end() ? 0.0f : found->second;
    return 1;
}

int consoleEnterState(void*, const char*, const char*, float, char*, size_t) { return 1; }
int consolePlayTransitionClip(void*, const char*, float, char*, size_t) { return 1; }

int consoleAccessScript(void*, const char*, const char*, const char*, int, float*, float, char* error, size_t size) {
    std::snprintf(error, size, "The command line runs one script: no other script is attached.");
    return 0;
}

void consoleLog(void*, int level, const char* message, const char* source, size_t line) {
    const char* tag = level == ASTER_ERROR ? "error" : level == ASTER_WARNING ? "warning" : "log";
    std::printf("[%s] %s (%s:%zu)\n", tag, message ? message : "", source ? source : "", line);
}

int consoleCall(void* user, const char* module, const char* function, const AsterValue* args,
                size_t count, AsterValue* result, char* error, size_t errorSize) {
    if (std::string_view(module) == "Keyboard") { // there is none here: nothing is pressed
        const bool name = std::string_view(function) == "name";
        *result = {};
        result->kind = name ? ASTER_VALUE_TEXT : ASTER_VALUE_NUMBER;
        result->text = name ? "" : nullptr;
        return 1;
    }
    if (std::string_view(module) == "Ui") { // no screen: a text only remembers what it was given
        auto& console = *static_cast<Console*>(user);
        const std::string name = function, member = name.substr(name.find('.') + 1);
        *result = {};
        if (member == "new") {
            result->number = static_cast<float>(++console.texts);
            if (count) console.textFields[std::to_string(console.texts) + (name.starts_with("Image") ? ".picture" : ".text")] = {args[0].kind, args[0].number, args[0].text ? args[0].text : ""};
            return 1;
        }
        if (member == "objective") return static_cast<int>(result->number = 1);
        const std::string id = name.starts_with("Objective") ? "objective" : std::to_string(static_cast<int>(args[0].number));
        if (member == "show" || member == "hide") console.textFields[id + ".visible"] = {ASTER_VALUE_NUMBER, member == "show" ? 1.0f : 0.0f, {}};
        auto& field = console.textFields[id + "." + member];
        if (count > 1) field = {args[1].kind, args[1].number, args[1].text ? args[1].text : ""};
        else if (!field.kind && (member == "text" || member == "picture" || member == "color" || member == "align")) field.kind = ASTER_VALUE_TEXT;
        result->kind = field.kind;
        result->number = field.number;
        result->text = field.text.c_str();
        return 1;
    }
    return static_cast<Console*>(user)->standard.call(module, function, args, count, result, error, errorSize);
}

// The engine module stubs plus the standard library's modules and functions.
AsterModuleRules commandLineRules() {
    AsterModuleRules rules = commandLineModuleRules();
    for (const AsterHostFunction& function : aster_std::functions()) {
        rules.functions.push_back({function.module, function.name, function.minArgs, function.maxArgs});
        if (std::find(rules.names.begin(), rules.names.end(), function.module) == rules.names.end())
            rules.names.push_back(function.module);
    }
    return rules;
}

// A dotted include (`include mygame.hud as hud;`) is a static module: the package's source is
// compiled into this script under the alias.
int consoleResolveModule(void* user, const char* name, char* source, size_t sourceSize, char* path,
                         size_t pathSize, char* error, size_t errorSize) {
    const auto& console = *static_cast<Console*>(user);
    const std::filesystem::path file = package_roots::resolveModule(name, console.scriptRoots, console.packageRoots);
    if (file.empty()) return 0; // not a package: the compiler falls back to a runtime script import
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        std::snprintf(error, errorSize, "Could not open %s.", file.string().c_str());
        return 0;
    }
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    const std::string pathText = utf8(file);
    if (text.size() + 1 > sourceSize || pathText.size() + 1 > pathSize) {
        std::snprintf(error, errorSize, "%s is too large.", file.string().c_str());
        return 0;
    }
    std::memcpy(source, text.c_str(), text.size() + 1);
    std::memcpy(path, pathText.c_str(), pathText.size() + 1);
    return 1;
}

struct RunResult {
    bool ok = true;
    std::string error;
    int exitCode = -1; // os.exit's code, when the script asked to stop
};

RunResult runScript(const std::filesystem::path& file, int frames, float dt,
                    const std::vector<std::string>& arguments) {
    RunResult result;
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        result.ok = false;
        result.error = "Could not open " + file.string() + ".";
        return result;
    }
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    const std::string pathText = utf8(file);
    char error[512] = {};

    AsterLibrary* library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
    if (!library) {
        result.ok = false;
        result.error = error;
        return result;
    }
    auto finish = [&](bool ok, const std::string& why) {
        asterDestroyLibrary(library);
        result.ok = ok;
        result.error = why;
        return result;
    };
    // The engine's module names are known (so `include Camera;` works); the values are stubs.
    AsterModuleRules rules = commandLineRules();
    std::vector<const char*> names, slots;
    for (const std::string& name : rules.names) names.push_back(name.c_str());
    for (const std::string& slot : rules.clipSlots) slots.push_back(slot.c_str());
    Console console;
    console.standard.arguments = arguments;
    console.scriptRoots = {std::filesystem::current_path() / "Assets" / "Scripts",
                           std::filesystem::current_path() / "Scripts"};
    console.packageRoots = {package_roots::projectPackages(std::filesystem::current_path()),
                            package_roots::userPackages()};
    AsterHostModules modules{};
    modules.user = &console;
    modules.names = names.data();
    modules.nameCount = names.size();
    modules.clipSlots = slots.data();
    modules.clipSlotCount = slots.size();
    modules.resolve_module = consoleResolveModule;
    std::vector<AsterHostFunction> functions;
    for (const AsterFunctionRule& f : rules.functions)
        functions.push_back({f.module.c_str(), f.name.c_str(), f.minArgs, f.maxArgs});
    modules.functions = functions.data();
    modules.functionCount = functions.size();

    AsterCompiledProgram* program = asterCompile(library, text.c_str(), pathText.c_str(), &modules,
                                                 error, sizeof(error));
    if (!program) return finish(false, error);
    auto finishProgram = [&](bool ok, const std::string& why) {
        asterFreeProgram(program);
        return finish(ok, why);
    };
    AsterHost host{};
    host.user = &console;
    host.set_property = consoleSet;
    host.get_property = consoleGet;
    host.set_object = consoleSetObject;
    host.set_clip = consoleSetClip;
    host.get_clip = consoleGetClip;
    host.enter_state = consoleEnterState;
    host.play_transition_clip = consolePlayTransitionClip;
    host.access_script = consoleAccessScript;
    host.log = consoleLog;
    host.call = consoleCall;

    AsterRuntimeState* state = asterCreateState();
    auto finishState = [&](bool ok, const std::string& why) {
        asterDestroyState(state);
        return finishProgram(ok, why);
    };
    if (!asterInitializeFields(program, state, error, sizeof(error)))
        return finishState(false, *error ? std::string(error) : "The script's fields failed to initialize.");
    if (asterHasEntry(program)) {
        // entry(group args) is the script's main: run it instead of the start phase.
        std::vector<const char*> values;
        for (const std::string& argument : arguments) values.push_back(argument.c_str());
        if (!asterCallEntry(&host, library, program, state, values.data(), values.size(), error, sizeof(error)))
            return finishState(false, *error ? std::string(error) : "The script's entry failed.");
    } else if (!asterExecute(&host, library, program, state, ASTER_PHASE_START, 0.0f, 0.0f, error, sizeof(error))) {
        return finishState(false, *error ? std::string(error) : "The script failed at startup.");
    }
    for (int frame = 0; frame < frames && console.standard.exitCode < 0; ++frame) {
        asterAdvanceTimers(state, dt);
        if (!asterExecute(&host, library, program, state, ASTER_PHASE_UPDATE, dt, 0.0f, error, sizeof(error)) ||
            !asterUpdateStates(&host, library, program, state, dt, error, sizeof(error)))
            return finishState(false, *error ? std::string(error) : "The script failed while updating.");
    }
    RunResult finished = finishState(true, {});
    finished.exitCode = console.standard.exitCode;
    return finished;
}

std::string jsonEscape(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned char>(c));
                out += buffer;
            } else {
                out += c;
            }
        }
    }
    return out;
}

const char* severityName(AsterLogLevel level) {
    switch (level) {
    case AsterLogLevel::Error: return "error";
    case AsterLogLevel::Warning: return "warning";
    default: return "info";
    }
}

// Compiles a script (and the modules it includes) without running it. `--json` prints
// {"file": ..., "diagnostics": [{"file", "line", "severity", "message"}]} for editors; the exit
// code is 1 when it does not compile.
int checkScript(const std::filesystem::path& file, bool json) {
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        std::fprintf(stderr, "Could not open %s.\n", file.string().c_str());
        return 1;
    }
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    Console console;
    console.scriptRoots = {std::filesystem::current_path() / "Assets" / "Scripts",
                           std::filesystem::current_path() / "Scripts"};
    console.packageRoots = {package_roots::projectPackages(std::filesystem::current_path()),
                            package_roots::userPackages()};
    AsterModuleRules rules = commandLineRules();
    rules.resolveModule = [&](const std::string& name, std::string& source, std::string& path,
                              std::string& error) {
        const std::filesystem::path resolved = package_roots::resolveModule(name, console.scriptRoots, console.packageRoots);
        if (resolved.empty()) return false; // not a package: the compiler keeps a runtime script import
        std::ifstream module(resolved, std::ios::binary);
        if (!module) {
            error = "Could not open " + resolved.string() + ".";
            return false;
        }
        source.assign(std::istreambuf_iterator<char>(module), std::istreambuf_iterator<char>());
        path = utf8(resolved);
        return true;
    };
    std::vector<AsterLogEntry> logs;
    const auto program = AsterScriptCompiler::compileSource(text, file, logs, rules);
    const std::string pathText = utf8(file);
    if (json) {
        std::printf("{\"file\":\"%s\",\"diagnostics\":[", jsonEscape(pathText).c_str());
        for (size_t i = 0; i < logs.size(); ++i) {
            const AsterLogEntry& entry = logs[i];
            const std::string source = entry.source.empty() ? pathText : utf8(entry.source);
            std::printf("%s{\"file\":\"%s\",\"line\":%zu,\"severity\":\"%s\",\"message\":\"%s\"}",
                        i ? "," : "", jsonEscape(source).c_str(), entry.line, severityName(entry.level),
                        jsonEscape(entry.message).c_str());
        }
        std::printf("]}\n");
    } else {
        for (const AsterLogEntry& entry : logs)
            std::printf("%s:%zu: %s: %s\n", utf8(entry.source.empty() ? file : entry.source).c_str(), entry.line,
                        severityName(entry.level), entry.message.c_str());
        if (logs.empty()) std::printf("%s: OK\n", pathText.c_str());
    }
    return program ? 0 : 1;
}

// Every *.test.ascript under `folder` runs on its own; a failure is an error or a failed assert.
int testScripts(const std::filesystem::path& folder, int frames, float dt) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        if (it->path().filename().string().ends_with(".test.ascript")) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    int failed = 0;
    for (const std::filesystem::path& file : files) {
        const RunResult result = runScript(file, frames, dt, {});
        const std::string name = utf8(std::filesystem::relative(file, folder, ec));
        if (result.ok) {
            std::printf("PASS %s\n", name.c_str());
        } else {
            std::printf("FAIL %s\n  %s\n", name.c_str(), result.error.c_str());
            ++failed;
        }
    }
    std::printf("%zu test(s), %d failed\n", files.size(), failed);
    return failed ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    std::filesystem::path root = package_roots::projectPackages(std::filesystem::current_path());
    std::filesystem::path outPath;
    int frames = 0;
    float dt = 1.0f / 60.0f;
    bool json = false;
    for (size_t i = 0; i < args.size();) {
        if (args[i] == "--json") {
            json = true;
            args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
        } else if (i + 1 < args.size() && args[i] == "--root") {
            root = std::filesystem::u8path(args[i + 1]);
            args.erase(args.begin() + static_cast<std::ptrdiff_t>(i), args.begin() + static_cast<std::ptrdiff_t>(i + 2));
        } else if (i + 1 < args.size() && args[i] == "--out") {
            outPath = std::filesystem::u8path(args[i + 1]);
            args.erase(args.begin() + static_cast<std::ptrdiff_t>(i), args.begin() + static_cast<std::ptrdiff_t>(i + 2));
        } else if (i + 1 < args.size() && args[i] == "--frames") {
            frames = std::max(std::atoi(args[i + 1].c_str()), 0);
            args.erase(args.begin() + static_cast<std::ptrdiff_t>(i), args.begin() + static_cast<std::ptrdiff_t>(i + 2));
        } else if (i + 1 < args.size() && args[i] == "--dt") {
            dt = std::max(std::strtof(args[i + 1].c_str(), nullptr), 0.0f);
            args.erase(args.begin() + static_cast<std::ptrdiff_t>(i), args.begin() + static_cast<std::ptrdiff_t>(i + 2));
        } else {
            ++i;
        }
    }
    if (args.empty()) return usage();
    if (args.size() == 1 && args[0] == "version") {
        std::printf("Aster language ABI %u\n", ASTER_ABI_VERSION);
        return 0;
    }
    if (args[0] == "run") {
        if (args.size() < 2) return usage();
        const std::vector<std::string> scriptArguments(args.begin() + 2, args.end());
        const RunResult result = runScript(std::filesystem::u8path(args[1]), frames, dt, scriptArguments);
        if (!result.ok) {
            std::fprintf(stderr, "%s\n", result.error.c_str());
            return 1;
        }
        return result.exitCode >= 0 ? result.exitCode : 0;
    }
    if (args[0] == "test") {
        if (args.size() > 2) return usage();
        return testScripts(args.size() == 2 ? std::filesystem::u8path(args[1]) : std::filesystem::current_path(),
                           frames, dt);
    }
    if (args[0] == "check") {
        if (args.size() != 2) return usage();
        return checkScript(std::filesystem::u8path(args[1]), json);
    }
    if (args.size() < 2 || args[0] != "package") return usage();
    PackageManager manager(root);
    std::string error;
    if (args[1] == "build") {
        if (args.size() != 3) return usage();
        std::filesystem::path written;
        if (!manager.build(std::filesystem::u8path(args[2]), outPath, error, &written)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("Built %s\n", written.string().c_str());
        return 0;
    }
    if (args[1] == "install") {
        if (args.size() != 3) return usage();
        if (!manager.install(std::filesystem::u8path(args[2]), error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("Installed into %s\n", root.string().c_str());
        return 0;
    }
    if (args[1] == "list") {
        const std::vector<PackageManager::Installed> packages = manager.installed(error);
        if (!error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        if (packages.empty()) std::printf("No packages in %s.\n", root.string().c_str());
        for (const PackageManager::Installed& package : packages)
            std::printf("%s %s\n", package.manifest.name.c_str(), package.manifest.version.text().c_str());
        return 0;
    }
    if (args[1] == "check") {
        if (!manager.consistent(error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("OK\n");
        return 0;
    }
    return usage();
}
