// The standard library's host modules: File rooted at a scratch folder, Os, Time and errors.
#include "stdlib/std.h"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

AsterValue number(float value) {
    AsterValue result{};
    result.kind = ASTER_VALUE_NUMBER;
    result.number = value;
    return result;
}

AsterValue text(const char* value) {
    AsterValue result{};
    result.kind = ASTER_VALUE_TEXT;
    result.text = value;
    return result;
}

void call(aster_std::Host& host, const char* module, const char* function,
          std::initializer_list<AsterValue> args, AsterValue& result) {
    std::vector<AsterValue> values(args);
    char error[512] = {};
    if (!host.call(module, function, values.data(), values.size(), &result, error, sizeof(error)))
        throw std::runtime_error(std::string(module) + "." + function + ": " + error);
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::filesystem::path scratch = argc > 1
            ? std::filesystem::u8path(argv[1])
            : std::filesystem::temp_directory_path() / "aster_std_test";
        std::filesystem::remove_all(scratch);
        std::filesystem::create_directories(scratch);
        aster_std::Host host(scratch); // File is rooted at the scratch folder
        host.arguments = {"one", "two"};
        AsterValue result;

        call(host, "file", "writeText", {text("save.txt"), text("hello")}, result);
        check(result.kind == ASTER_VALUE_NUMBER && result.number == 1, "writeText");
        call(host, "file", "exists", {text("save.txt")}, result);
        check(result.number == 1, "exists");
        call(host, "file", "readText", {text("save.txt")}, result);
        check(result.kind == ASTER_VALUE_TEXT && std::string(result.text) == "hello", "readText");
        call(host, "file", "remove", {text("save.txt")}, result);
        call(host, "file", "exists", {text("save.txt")}, result);
        check(result.number == 0, "remove");

        call(host, "os", "argumentCount", {}, result);
        check(result.number == 2, "argumentCount");
        call(host, "os", "argument", {number(1)}, result);
        check(std::string(result.text) == "two", "argument");
        call(host, "os", "env", {text("PATH")}, result);
        check(result.kind == ASTER_VALUE_TEXT && !std::string(result.text).empty(), "env");
        call(host, "time", "now", {}, result);
        check(result.number > 1.0e9f, "time.now");
        call(host, "os", "exit", {number(7)}, result);
        check(host.exitCode == 7, "os.exit");

        char error[128] = {};
        check(host.call("io", "nope", nullptr, 0, &result, error, sizeof(error)) == 0 &&
              std::string(error).find("Unknown") != std::string::npos, "unknown function");

        std::filesystem::remove_all(scratch);
        std::cout << "aster_std: OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "aster_std: " << error.what() << "\n";
        return 1;
    }
}
