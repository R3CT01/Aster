#include "script/aster_abi.h"
#include "script/aster_script.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// The C ABI handles: thin holders over the language's C++ objects, so nothing about the
// implementation crosses the boundary.
struct AsterLibrary {};
struct AsterCompiledProgram {
    std::shared_ptr<const AsterProgram> program;
};
struct AsterRuntimeState {
    AsterScriptState state;
};

namespace {
void copyError(const std::string& message, char* error, size_t errorSize) {
    if (!error || errorSize == 0) return;
    const size_t length = std::min(message.size(), errorSize - 1);
    std::memcpy(error, message.data(), length);
    error[length] = '\0';
}

AsterScriptBindings bindingsFrom(const AsterHost& host) {
    AsterScriptBindings bindings;
    if (host.set_property)
        bindings.set = [host](const std::string& name, float value, std::string& error) {
            char message[512] = {};
            if (host.set_property(host.user, name.c_str(), value, message, sizeof(message))) return true;
            error = message;
            return false;
        };
    if (host.get_property)
        bindings.get = [host](const std::string& name, float& value, std::string& error) {
            char message[512] = {};
            if (host.get_property(host.user, name.c_str(), &value, message, sizeof(message))) return true;
            error = message;
            return false;
        };
    if (host.set_object)
        bindings.setObject = [host](const std::string& name, const std::string& id, std::string& error) {
            char message[512] = {};
            if (host.set_object(host.user, name.c_str(), id.c_str(), message, sizeof(message))) return true;
            error = message;
            return false;
        };
    if (host.set_clip)
        bindings.setClip = [host](const std::string& field, const std::string& property, float value,
                                  std::string& error) {
            char message[512] = {};
            if (host.set_clip(host.user, field.c_str(), property.c_str(), value, message, sizeof(message))) return true;
            error = message;
            return false;
        };
    if (host.get_clip)
        bindings.getClip = [host](const std::string& field, const std::string& property, float& value,
                                  std::string& error) {
            char message[512] = {};
            if (host.get_clip(host.user, field.c_str(), property.c_str(), &value, message, sizeof(message))) return true;
            error = message;
            return false;
        };
    if (host.enter_state)
        bindings.enterState = [host](const std::string& state, const std::string& clip, float fade,
                                     std::string& error) {
            char message[512] = {};
            if (host.enter_state(host.user, state.c_str(), clip.c_str(), fade, message, sizeof(message))) return true;
            error = message;
            return false;
        };
    if (host.play_transition_clip)
        bindings.playTransitionClip = [host](const std::string& clip, float fade, std::string& error) {
            char message[512] = {};
            if (host.play_transition_clip(host.user, clip.c_str(), fade, message, sizeof(message))) return true;
            error = message;
            return false;
        };
    if (host.access_script)
        bindings.accessScript = [host](const std::string& script, const std::string& member,
                                       const std::string& target, AsterMemberAccess access, float& value,
                                       float delta, AsterScriptExecution&, std::vector<AsterLogEntry>&,
                                       std::string& error) {
            char message[512] = {};
            if (host.access_script(host.user, script.c_str(), member.c_str(), target.c_str(),
                                   static_cast<int>(access), &value, delta, message, sizeof(message)))
                return true;
            error = message;
            return false;
        };
    if (host.call)
        bindings.callHost = [host](const std::string& module, const std::string& function,
                                   const std::vector<AsterScriptValue>& args, AsterScriptValue& result,
                                   std::string& error) {
            std::vector<AsterValue> values(args.size());
            for (size_t i = 0; i < args.size(); ++i) {
                const bool text = args[i].kind == AsterScriptValue::Kind::Text;
                values[i].kind = text ? ASTER_VALUE_TEXT : ASTER_VALUE_NUMBER;
                values[i].number = args[i].number;
                values[i].text = text ? args[i].text.c_str() : nullptr;
            }
            AsterValue out{};
            char message[512] = {};
            if (!host.call(host.user, module.c_str(), function.c_str(), values.data(), values.size(),
                           &out, message, sizeof(message))) {
                error = message;
                return false;
            }
            result.kind = out.kind == ASTER_VALUE_TEXT ? AsterScriptValue::Kind::Text
                                                       : AsterScriptValue::Kind::Number;
            result.number = out.number;
            if (out.text) result.text = out.text;
            return true;
        };
    return bindings;
}

AsterModuleRules modulesFrom(const AsterHostModules* modules) {
    AsterModuleRules rules;
    if (!modules) return rules;
    const AsterHostModules table = *modules;
    if (table.names && table.nameCount) rules.names.assign(table.names, table.names + table.nameCount);
    if (table.clipSlots && table.clipSlotCount)
        rules.clipSlots.assign(table.clipSlots, table.clipSlots + table.clipSlotCount);
    if (table.pathModules && table.pathModuleCount)
        rules.pathModules.assign(table.pathModules, table.pathModules + table.pathModuleCount);
    if (table.property)
        rules.property = [table](const std::string& module, const std::string& property, bool write,
                                 std::string& error) {
            char message[512] = {};
            if (table.property(table.user, module.c_str(), property.c_str(), write ? 1 : 0,
                               message, sizeof(message)))
                return true;
            error = message;
            return false;
        };
    if (table.clip_property)
        rules.clipProperty = [table](const std::string& field, const std::string& property, bool write,
                                     std::string& error) {
            char message[512] = {};
            if (table.clip_property(table.user, field.c_str(), property.c_str(), write ? 1 : 0,
                                   message, sizeof(message)))
                return true;
            error = message;
            return false;
        };
    if (table.named_property)
        rules.namedProperty = [table](const std::string& module, const std::string& property, int& kind,
                                      std::string& error) {
            char message[512] = {};
            if (table.named_property(table.user, module.c_str(), property.c_str(), &kind, message, sizeof(message)))
                return true;
            error = message; // empty when it simply is not a named property
            return false;
        };
    if (table.resolve_module)
        rules.resolveModule = [table](const std::string& name, std::string& source, std::string& path,
                                      std::string& error) {
            std::vector<char> sourceBuffer(1u << 20), pathBuffer(1024), errorBuffer(512);
            if (!table.resolve_module(table.user, name.c_str(), sourceBuffer.data(), sourceBuffer.size(),
                                      pathBuffer.data(), pathBuffer.size(), errorBuffer.data(), errorBuffer.size())) {
                error = errorBuffer.data();
                return false;
            }
            source = sourceBuffer.data();
            path = pathBuffer.data();
            return true;
        };
    for (size_t i = 0; table.functions && i < table.functionCount; ++i) {
        const AsterHostFunction& function = table.functions[i];
        rules.functions.push_back({function.module ? function.module : "",
                                   function.name ? function.name : "",
                                   function.minArgs, function.maxArgs});
    }
    return rules;
}

// Passes the language's diagnostics to the host's log callback, and the last one to `error`.
void forwardLogs(const AsterHost* host, const std::vector<AsterLogEntry>& logs, char* error, size_t errorSize) {
    if (host)
        for (const AsterLogEntry& entry : logs)
            if (host->log)
                host->log(host->user, static_cast<int>(entry.level), entry.message.c_str(),
                          entry.source.string().c_str(), entry.line);
    if (!logs.empty()) copyError(logs.back().message, error, errorSize);
}
} // namespace

extern "C" uint32_t asterAbiVersion(void) { return ASTER_ABI_VERSION; }

extern "C" AsterLibrary* asterCreateLibrary(uint32_t callerAbiVersion, char* error, size_t errorSize) {
    if (callerAbiVersion != ASTER_ABI_VERSION) {
        copyError("Aster ABI mismatch: the host was built for version " + std::to_string(callerAbiVersion) +
                      ", this language library is version " + std::to_string(ASTER_ABI_VERSION) + ".",
                  error, errorSize);
        return nullptr;
    }
    return new AsterLibrary();
}

extern "C" void asterDestroyLibrary(AsterLibrary* library) { delete library; }

extern "C" AsterCompiledProgram* asterCompile(AsterLibrary* library, const char* source, const char* path,
                                              const AsterHostModules* modules, char* error, size_t errorSize) {
    if (!library || !source) {
        copyError("asterCompile needs a library and source text.", error, errorSize);
        return nullptr;
    }
    std::vector<AsterLogEntry> logs;
    const std::filesystem::path sourcePath = path ? std::filesystem::u8path(path) : std::filesystem::path();
    auto program = AsterScriptCompiler::compileSource(source, sourcePath, logs, modulesFrom(modules));
    if (!program) {
        copyError(logs.empty() ? "Compile failed." : logs.back().message, error, errorSize);
        return nullptr;
    }
    return new AsterCompiledProgram{std::move(program)};
}

extern "C" void asterFreeProgram(AsterCompiledProgram* program) { delete program; }

extern "C" AsterRuntimeState* asterCreateState(void) { return new AsterRuntimeState(); }

extern "C" void asterDestroyState(AsterRuntimeState* state) { delete state; }

extern "C" int asterInitializeFields(const AsterCompiledProgram* program, AsterRuntimeState* state,
                                     char* error, size_t errorSize) {
    if (!program || !state) {
        copyError("asterInitializeFields needs a program and a state.", error, errorSize);
        return 0;
    }
    AsterScriptCompiler::initializeFields(*program->program, state->state);
    return 1;
}

extern "C" int asterSetVariable(AsterRuntimeState* state, const char* name, float value) {
    if (!state || !name) return 0;
    AsterScriptCompiler::setVariable(state->state, name, value);
    return 1;
}

extern "C" int asterSetText(AsterRuntimeState* state, const char* name, const char* text) {
    if (!state || !name || !text) return 0;
    AsterScriptCompiler::setText(state->state, name, text);
    return 1;
}

extern "C" size_t asterGetText(const AsterRuntimeState* state, const char* name, char* text, size_t size) {
    if (text && size) text[0] = '\0';
    std::string value;
    if (!state || !name || !AsterScriptCompiler::getText(state->state, name, value)) return 0;
    copyError(value, text, size); // cuts off at the buffer's end
    return value.size();
}

extern "C" int asterSetObjectReference(AsterRuntimeState* state, const char* name, const char* persistentId) {
    if (!state || !name || !persistentId) return 0;
    state->state.objectReferences[name] = persistentId;
    return 1;
}

extern "C" int asterSetClipReference(AsterRuntimeState* state, const char* name, const char* asset) {
    if (!state || !name || !asset) return 0;
    state->state.clips[name] = asset;
    return 1;
}

extern "C" int asterGetVariable(const AsterRuntimeState* state, const char* name, float* value) {
    if (!state || !name || !value) return 0;
    const auto found = state->state.variables.find(name);
    if (found == state->state.variables.end()) return 0;
    *value = found->second;
    return 1;
}

extern "C" int asterGetObjectReference(const AsterRuntimeState* state, const char* name, const char** value) {
    if (!state || !name || !value) return 0;
    const auto found = state->state.objectReferences.find(name);
    if (found == state->state.objectReferences.end()) return 0;
    *value = found->second.c_str();
    return 1;
}

extern "C" int asterGetClipReference(const AsterRuntimeState* state, const char* name, const char** value) {
    if (!state || !name || !value) return 0;
    const auto found = state->state.clips.find(name);
    if (found == state->state.clips.end()) return 0;
    *value = found->second.c_str();
    return 1;
}

extern "C" size_t asterObjectReferences(const AsterRuntimeState* state, const char** names,
                                        const char** values, size_t capacity) {
    if (!state) return 0;
    size_t count = 0;
    for (const auto& [name, value] : state->state.objectReferences) {
        if (names && values && count < capacity) {
            names[count] = name.c_str();
            values[count] = value.c_str();
        }
        ++count;
    }
    return count;
}

extern "C" int asterExecute(const AsterHost* host, AsterLibrary* library, const AsterCompiledProgram* program,
                            AsterRuntimeState* state, int phase, float argument, float extra,
                            char* error, size_t errorSize) {
    if (!library || !program || !state || phase < ASTER_PHASE_START || phase > ASTER_PHASE_EVENT) {
        copyError("asterExecute needs a library, a program, a state and a known phase.", error, errorSize);
        return 0;
    }
    const auto callback = static_cast<AsterScriptPhase>(phase);
    if (callback == AsterScriptPhase::Marker) {
        state->state.eventValue = argument;
        state->state.eventExtra = extra;
    }
    const AsterScriptBindings bindings = host ? bindingsFrom(*host) : AsterScriptBindings{};
    std::vector<AsterLogEntry> logs;
    const bool ok = AsterScriptCompiler::execute(*program->program, state->state, callback, argument,
                                                 bindings, logs);
    forwardLogs(host, logs, error, errorSize);
    return ok ? 1 : 0;
}

extern "C" int asterUpdateStates(const AsterHost* host, AsterLibrary* library,
                                 const AsterCompiledProgram* program, AsterRuntimeState* state,
                                 float deltaTime, char* error, size_t errorSize) {
    if (!library || !program || !state) {
        copyError("asterUpdateStates needs a library, a program and a state.", error, errorSize);
        return 0;
    }
    const AsterScriptBindings bindings = host ? bindingsFrom(*host) : AsterScriptBindings{};
    std::vector<AsterLogEntry> logs;
    const bool ok = AsterScriptCompiler::updateStates(*program->program, state->state, deltaTime,
                                                      bindings, logs);
    forwardLogs(host, logs, error, errorSize);
    return ok ? 1 : 0;
}

extern "C" void asterAdvanceTimers(AsterRuntimeState* state, float deltaTime) {
    if (state) AsterScriptCompiler::advanceTimers(state->state, deltaTime);
}

extern "C" float asterStateTime(const AsterRuntimeState* state) {
    return state ? state->state.stateTime : 0.0f;
}

extern "C" int asterHasCallback(const AsterCompiledProgram* program, int phase) {
    if (!program || phase < ASTER_PHASE_START || phase > ASTER_PHASE_EVENT) return 0;
    return AsterScriptCompiler::hasCallback(*program->program, static_cast<AsterScriptPhase>(phase)) ? 1 : 0;
}

extern "C" int asterDispatchTriggerBoundary(const AsterHost* host, const AsterCompiledProgram* program,
                                            AsterRuntimeState* state, int* wasInside, int inside,
                                            char* error, size_t errorSize) {
    if (!program || !state || !wasInside) {
        copyError("asterDispatchTriggerBoundary needs a program, a state and wasInside.", error, errorSize);
        return 0;
    }
    bool was = *wasInside != 0;
    const AsterScriptBindings bindings = host ? bindingsFrom(*host) : AsterScriptBindings{};
    std::vector<AsterLogEntry> logs;
    const bool ok = AsterScriptCompiler::dispatchTriggerBoundary(*program->program, state->state, was,
                                                                 inside != 0, bindings, logs);
    *wasInside = was ? 1 : 0;
    forwardLogs(host, logs, error, errorSize);
    return ok ? 1 : 0;
}

extern "C" int asterAccessPublic(const AsterHost* host, AsterLibrary* library,
                                 const AsterCompiledProgram* program, AsterRuntimeState* state,
                                 const char* member, int access, float* value, float deltaTime,
                                 char* error, size_t errorSize) {
    if (!library || !program || !state || !member || !value || access < ASTER_ACCESS_RESOLVE ||
        access > ASTER_ACCESS_CALL) {
        copyError("asterAccessPublic needs a library, a program, a state, a member and a value.",
                  error, errorSize);
        return 0;
    }
    const AsterScriptBindings bindings = host ? bindingsFrom(*host) : AsterScriptBindings{};
    AsterScriptExecution execution;
    std::vector<AsterLogEntry> logs;
    std::string message;
    const bool ok = AsterScriptCompiler::accessPublic(*program->program, state->state, member,
        static_cast<AsterMemberAccess>(access), *value, deltaTime, bindings, execution, logs, message);
    forwardLogs(host, logs, error, errorSize);
    if (!ok) copyError(message.empty() ? "Access failed." : message, error, errorSize);
    return ok ? 1 : 0;
}

extern "C" int asterHasEntry(const AsterCompiledProgram* program) {
    return program && AsterScriptCompiler::hasEntry(*program->program) ? 1 : 0;
}

extern "C" int asterCallEntry(const AsterHost* host, AsterLibrary*, const AsterCompiledProgram* program,
                              AsterRuntimeState* state, const char* const* arguments, size_t count,
                              char* error, size_t errorSize) {
    if (!program || !state) {
        copyError("asterCallEntry needs a program and a state.", error, errorSize);
        return 0;
    }
    std::vector<std::string> values;
    for (size_t i = 0; i < count; ++i) values.emplace_back(arguments && arguments[i] ? arguments[i] : "");
    const AsterScriptBindings bindings = host ? bindingsFrom(*host) : AsterScriptBindings{};
    std::vector<AsterLogEntry> logs;
    std::string message;
    bool found = false;
    const bool ok = AsterScriptCompiler::callEntry(*program->program, state->state, values, bindings,
                                                   logs, found, message);
    forwardLogs(host, logs, error, errorSize);
    if (!found) {
        copyError("The script has no entry function.", error, errorSize);
        return 0;
    }
    if (!ok) {
        copyError(message.empty() ? "entry failed." : message, error, errorSize);
        return 0;
    }
    return 1;
}

extern "C" size_t asterExposedFields(const AsterCompiledProgram* program, AsterFieldInfo* fields,
                                     size_t capacity) {
    if (!program) return 0;
    const auto& exposed = AsterScriptCompiler::exposedFields(*program->program);
    for (size_t i = 0; i < exposed.size() && fields && i < capacity; ++i) {
        fields[i].name = exposed[i].name.c_str();
        fields[i].type = static_cast<int>(exposed[i].type);
        fields[i].defaultValue = exposed[i].defaultValue;
        fields[i].defaultText = exposed[i].defaultText.c_str();
    }
    return exposed.size();
}

extern "C" size_t asterClipSlots(const AsterCompiledProgram* program, AsterClipSlotInfo* slots, size_t capacity) {
    if (!program) return 0;
    const auto& bound = AsterScriptCompiler::clipSlots(*program->program);
    for (size_t i = 0; i < bound.size() && slots && i < capacity; ++i) {
        slots[i].slot = bound[i].slot.c_str();
        slots[i].field = bound[i].field.c_str();
        slots[i].line = bound[i].line;
    }
    return bound.size();
}

extern "C" size_t asterStates(const AsterCompiledProgram* program, AsterStateInfo* states, size_t capacity) {
    if (!program) return 0;
    const auto& defined = AsterScriptCompiler::states(*program->program);
    for (size_t i = 0; i < defined.size() && states && i < capacity; ++i) {
        states[i].name = defined[i].name.c_str();
        states[i].clip = defined[i].clip.c_str();
        states[i].line = defined[i].line;
        states[i].statementBegin = defined[i].statementSpan.begin;
        states[i].statementEnd = defined[i].statementSpan.end;
    }
    return defined.size();
}

extern "C" size_t asterTransitions(const AsterCompiledProgram* program, AsterTransitionInfo* out, size_t capacity) {
    if (!program) return 0;
    const auto& list = AsterScriptCompiler::transitions(*program->program);
    for (size_t i = 0; i < list.size() && out && i < capacity; ++i) {
        out[i].from = list[i].from.c_str();
        out[i].to = list[i].to.c_str();
        out[i].condition = list[i].condition.c_str();
        out[i].fade = list[i].fade;
        out[i].line = list[i].line;
        out[i].conditionBegin = list[i].conditionSpan.begin;
        out[i].conditionEnd = list[i].conditionSpan.end;
        out[i].fadeBegin = list[i].fadeSpan.begin;
        out[i].fadeEnd = list[i].fadeSpan.end;
        out[i].statementBegin = list[i].statementSpan.begin;
        out[i].statementEnd = list[i].statementSpan.end;
        out[i].clip = list[i].clip.c_str();
        out[i].clipBegin = list[i].clipSpan.begin;
        out[i].clipEnd = list[i].clipSpan.end;
    }
    return list.size();
}

extern "C" size_t asterAssignments(const AsterCompiledProgram* program, AsterAssignmentInfo* out, size_t capacity) {
    if (!program) return 0;
    const auto& list = AsterScriptCompiler::assignments(*program->program);
    size_t conditionStart = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        if (out && i < capacity) {
            out[i].target = list[i].target.c_str();
            out[i].expression = list[i].expression.c_str();
            out[i].phase = static_cast<int>(list[i].phase);
            out[i].line = list[i].line;
            out[i].expressionBegin = list[i].expressionSpan.begin;
            out[i].expressionEnd = list[i].expressionSpan.end;
            out[i].statementBegin = list[i].statementSpan.begin;
            out[i].statementEnd = list[i].statementSpan.end;
            out[i].conditionStart = conditionStart;
            out[i].conditionCount = list[i].conditions.size();
        }
        conditionStart += list[i].conditions.size();
    }
    return list.size();
}

extern "C" size_t asterConditions(const AsterCompiledProgram* program, AsterConditionInfo* out, size_t capacity) {
    if (!program) return 0;
    const auto& list = AsterScriptCompiler::assignments(*program->program);
    size_t count = 0;
    for (const AsterAssignment& assignment : list)
        for (size_t c = 0; c < assignment.conditions.size(); ++c, ++count) {
            if (!out || count >= capacity) continue;
            out[count].text = assignment.conditions[c].c_str();
            out[count].begin = c < assignment.conditionSpans.size() ? assignment.conditionSpans[c].begin : 0;
            out[count].end = c < assignment.conditionSpans.size() ? assignment.conditionSpans[c].end : 0;
        }
    return count;
}

extern "C" size_t asterModules(const AsterCompiledProgram* program, const char** names, size_t capacity) {
    if (!program) return 0;
    const auto& modules = AsterScriptCompiler::modules(*program->program);
    for (size_t i = 0; i < modules.size() && names && i < capacity; ++i) names[i] = modules[i].c_str();
    return modules.size();
}

extern "C" const char* asterSource(const AsterCompiledProgram* program) {
    return program ? AsterScriptCompiler::source(*program->program).c_str() : "";
}

extern "C" void asterBlockEnds(const AsterCompiledProgram* program, size_t* start, size_t* update) {
    const AsterBlockEnds ends = program ? AsterScriptCompiler::blockEnds(*program->program) : AsterBlockEnds{};
    if (start) *start = ends.start;
    if (update) *update = ends.update;
}
