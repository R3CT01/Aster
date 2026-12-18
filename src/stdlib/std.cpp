#include "stdlib/std.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>

namespace aster_std {
namespace {

const std::vector<AsterHostFunction>& functionList() {
    static const std::vector<AsterHostFunction> list = {
        {"io", "print", 1, 1},       {"io", "println", 1, 1},   {"io", "eprintln", 1, 1},
        {"file", "readText", 1, 1},  {"file", "writeText", 2, 2}, {"file", "exists", 1, 1},
        {"file", "remove", 1, 1},
        {"os", "cwd", 0, 0},         {"os", "env", 1, 1},       {"os", "argument", 1, 1},
        {"os", "argumentCount", 0, 0}, {"os", "exit", 1, 1},
        {"time", "now", 0, 0},       {"time", "sleep", 1, 1},
    };
    return list;
}

} // namespace

const std::vector<AsterHostFunction>& functions() { return functionList(); }

Host::Host(std::filesystem::path root) : root_(std::move(root)) {}

int Host::call(const char* module, const char* function, const AsterValue* args, size_t count,
               AsterValue* result, char* error, size_t errorSize) {
    const std::string name = std::string(module ? module : "") + "." + (function ? function : "");
    auto number = [&](size_t index) { return args && index < count ? args[index].number : 0.0f; };
    auto text = [&](size_t index) -> std::string {
        if (!args || index >= count || args[index].kind != ASTER_VALUE_TEXT || !args[index].text)
            return {};
        return args[index].text;
    };
    auto asText = [&](size_t index) {
        if (args && index < count && args[index].kind == ASTER_VALUE_TEXT && args[index].text)
            return std::string(args[index].text);
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%g", number(index));
        return std::string(buffer);
    };
    auto fail = [&](const std::string& message) {
        if (error && errorSize) std::snprintf(error, errorSize, "%s", message.c_str());
        return 0;
    };
    auto setNumber = [&](float value) {
        if (result) {
            result->kind = ASTER_VALUE_NUMBER;
            result->number = value;
            result->text = nullptr;
        }
        return 1;
    };
    auto setText = [&](const std::string& value) {
        textResult_ = value;
        if (result) {
            result->kind = ASTER_VALUE_TEXT;
            result->number = 0.0f;
            result->text = textResult_.c_str();
        }
        return 1;
    };
    auto path = [&](const std::string& value) {
        return root_.empty() ? std::filesystem::u8path(value) : root_ / std::filesystem::u8path(value);
    };

    if (name == "io.print" || name == "io.println" || name == "io.eprintln") {
        FILE* stream = name == "io.eprintln" ? stderr : stdout;
        std::fputs(asText(0).c_str(), stream);
        if (name != "io.print") std::fputc('\n', stream);
        std::fflush(stream);
        return setNumber(0);
    }
    if (name == "file.readText") {
        std::ifstream input(path(text(0)), std::ios::binary);
        if (!input) return fail("Could not open " + text(0) + ".");
        return setText({std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()});
    }
    if (name == "file.writeText") {
        std::ofstream output(path(text(0)), std::ios::binary | std::ios::trunc);
        if (!output) return fail("Could not write " + text(0) + ".");
        output << text(1);
        if (!output) return fail("Could not write " + text(0) + ".");
        return setNumber(1);
    }
    if (name == "file.exists") {
        std::error_code ec;
        return setNumber(std::filesystem::exists(path(text(0)), ec) ? 1.0f : 0.0f);
    }
    if (name == "file.remove") {
        std::error_code ec;
        return setNumber(std::filesystem::remove(path(text(0)), ec) ? 1.0f : 0.0f);
    }
    if (name == "os.cwd") return setText(std::filesystem::current_path().string());
    if (name == "os.env") {
        const char* value = std::getenv(text(0).c_str());
        return setText(value ? value : "");
    }
    if (name == "os.argument") {
        const size_t index = static_cast<size_t>(std::max(number(0), 0.0f));
        return setText(index < arguments.size() ? arguments[index] : std::string());
    }
    if (name == "os.argumentCount") return setNumber(static_cast<float>(arguments.size()));
    if (name == "os.exit") {
        exitCode = static_cast<int>(number(0));
        return setNumber(0);
    }
    if (name == "time.now") {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        return setNumber(std::chrono::duration<float>(now).count());
    }
    if (name == "time.sleep") {
        std::this_thread::sleep_for(std::chrono::duration<float>(std::max(number(0), 0.0f)));
        return setNumber(0);
    }
    return fail("Unknown standard library function '" + name + "'.");
}

} // namespace aster_std
