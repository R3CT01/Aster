#pragma once

// The Aster standard library: Io, File, Os and Time as host modules. A host links it and installs
// its function list and call callback; the language itself stays free of the operating system.

#include "script/aster_abi.h"

#include <filesystem>
#include <string>
#include <vector>

namespace aster_std {

// The Module.function entries the modules provide (for AsterHostModules::functions).
const std::vector<AsterHostFunction>& functions();

// The implementation. `root` restricts File to a folder (empty = the whole filesystem, the
// command line's default); `arguments` is what os.argument(i) returns.
class Host {
public:
    explicit Host(std::filesystem::path root = {});

    std::vector<std::string> arguments;
    // os.exit(code) sets this (-1 = none): the host checks it after running and stops.
    int exitCode = -1;

    // Runs one Module.function call, the C ABI's AsterHost::call convention (1 on success).
    int call(const char* module, const char* function, const AsterValue* args, size_t count,
             AsterValue* result, char* error, size_t errorSize);

private:
    std::filesystem::path root_;
    std::string textResult_; // what a text AsterValue result points at
};

} // namespace aster_std
