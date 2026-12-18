// A tiny game-engine host: one object with a script attached, a Transform module, the frame loop
// and an Inspector-style dump of the script's exposed fields. Build and run it, then pass your
// own .ascript file to run that instead.
//
//   aster_host_example [script.ascript]

#include "script/aster_abi.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

struct Object {
    std::string name;
    Vec3 position;
    float speed = 0;
};

struct Host {
    Object* self = nullptr;
};

// ---- The Transform module the engine gives scripts ----------------------------------------------
int moduleProperty(void*, const char* module, const char* property, int, char* error, size_t size) {
    const bool known = std::strcmp(module, "Transform") == 0 &&
        (std::strcmp(property, "x") == 0 || std::strcmp(property, "y") == 0 ||
         std::strcmp(property, "z") == 0 || std::strcmp(property, "speed") == 0);
    if (known) return 1;
    std::snprintf(error, size, "'%s.%s' is not a Transform property.", module, property);
    return 0;
}

int setProperty(void* user, const char* name, float value, char* error, size_t size) {
    Object& self = *static_cast<Host*>(user)->self;
    const std::string property(name);
    if (property == "Transform.x") self.position.x = value;
    else if (property == "Transform.y") self.position.y = value;
    else if (property == "Transform.z") self.position.z = value;
    else if (property == "Transform.speed") self.speed = value;
    else {
        std::snprintf(error, size, "Cannot write '%s'.", name);
        return 0;
    }
    return 1;
}

int getProperty(void* user, const char* name, float* value, char* error, size_t size) {
    const Object& self = *static_cast<Host*>(user)->self;
    const std::string property(name);
    if (property == "Transform.x") *value = self.position.x;
    else if (property == "Transform.y") *value = self.position.y;
    else if (property == "Transform.z") *value = self.position.z;
    else if (property == "Transform.speed") *value = self.speed;
    else {
        std::snprintf(error, size, "Cannot read '%s'.", name);
        return 0;
    }
    return 1;
}

void logMessage(void*, int level, const char* message, const char* source, size_t line) {
    const char* tag = level == ASTER_ERROR ? "error" : level == ASTER_WARNING ? "warning" : "log";
    std::printf("[%s] %s (%s:%zu)\n", tag, message ? message : "", source ? source : "", line);
}

const char* kDefaultScript =
    "include Transform;\n"
    "expose float speed = 2;\n"
    "vec start = vec(1, 2, 3);\n"
    "on_start {\n"
    "    Transform.x = start.x;\n"
    "    Transform.y = start.y;\n"
    "}\n"
    "on_update(deltaTime) {\n"
    "    Transform.x = Transform.x + speed * deltaTime;\n"
    "    if (Transform.x > 8) { Transform.speed = 0; log(\"stopped\"); }\n"
    "}\n";

} // namespace

int main(int argc, char** argv) {
    std::string source = kDefaultScript;
    std::string path = "inline.ascript";
    if (argc > 1) {
        std::ifstream input(argv[1], std::ios::binary);
        if (!input) {
            std::fprintf(stderr, "Could not open %s.\n", argv[1]);
            return 1;
        }
        source.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        path = argv[1];
    }

    char error[512] = {};
    AsterLibrary* library = asterCreateLibrary(ASTER_ABI_VERSION, error, sizeof(error));
    if (!library) {
        std::fprintf(stderr, "%s\n", error);
        return 1;
    }

    // What the engine offers at compile time: the module names (and their property rules).
    const char* names[] = {"Transform"};
    AsterHostModules modules{};
    modules.names = names;
    modules.nameCount = 1;
    modules.property = moduleProperty;

    AsterCompiledProgram* program = asterCompile(library, source.c_str(), path.c_str(), &modules,
                                                 error, sizeof(error));
    if (!program) {
        std::fprintf(stderr, "%s:%s\n", path.c_str(), error);
        asterDestroyLibrary(library);
        return 1;
    }

    Object object{"Player", {}, 0};
    Host host{&object};
    AsterHost table{};
    table.user = &host;
    table.set_property = setProperty;
    table.get_property = getProperty;
    table.log = logMessage;

    AsterRuntimeState* state = asterCreateState();
    asterInitializeFields(program, state, error, sizeof(error));
    asterSetVariable(state, "speed", 4); // the Inspector overrides the default

    auto run = [&](int phase, float delta, float extra) {
        if (asterExecute(&table, library, program, state, phase, delta, extra, error, sizeof(error))) return true;
        std::fprintf(stderr, "%s\n", error);
        return false;
    };

    if (run(ASTER_PHASE_START, 0, 0)) {
        for (int frame = 0; frame < 6; ++frame) {
            asterAdvanceTimers(state, 0.25f);
            if (!run(ASTER_PHASE_UPDATE, 0.25f, 0)) break;
        }
    }

    std::printf("%s at (%.2f, %.2f, %.2f)\n", object.name.c_str(), object.position.x,
                object.position.y, object.position.z);

    // The Inspector: every exposed field with its current value.
    AsterFieldInfo fields[8];
    const size_t count = asterExposedFields(program, fields, 8);
    for (size_t i = 0; i < count; ++i) {
        float value = 0;
        asterGetVariable(state, fields[i].name, &value);
        std::printf("  %s = %g (type %d)\n", fields[i].name, value, fields[i].type);
    }

    asterDestroyState(state);
    asterFreeProgram(program);
    asterDestroyLibrary(library);
    return 0;
}
