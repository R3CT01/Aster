#include "script/aster_script.h"

#include <fstream>
#include <array>
#include <iterator>
#include <charconv>
#include <cmath>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <random>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

// What a declared variable holds. Every value is a float at runtime; an int truncates on store.
enum class AsterValueType : uint8_t { Float, Int, String, Vec, Group, Object, Bool };

enum class Op {
    Literal, LiteralString, Load, LoadSlot, StoreSlot, DeclareLocal, DeltaTime, EventValue, EventExtra, StartTimer, TimerFinished, Store, SetProperty, SetObjectProperty, GetProperty, SetClipProperty, GetClipProperty, HostCall,
    NewHostObject, HostObject, CallHostMethod,
    NewInstance, GetField, SetField, CallMethod, MakeVec, GetVec, SetVec, VecLength, MakeGroup, GroupAdd, GroupLength, GroupGet, GroupSet, GroupRemove, GroupInsert, GroupContains, StringLength, StringIndex, Assert, CopyValue, MakeConstant, LoadObject, StoreObject, SetObjectValue,
    Math,
    Log, LogValue, Negate, Not, Add, Subtract, Multiply, Divide, Truncate, Truth,
    Equal, Unequal, Greater, Less, GreaterEqual, LessEqual, Jump, JumpIfFalse, JumpIfTrue,
    ReadScript, WriteScript, CallScript, CallLocal, Discard, Return,
    TryBegin, TryEnd, Throw
};

// Math.<name>: the language's own math library (no host needed)
enum class MathFn : int {
    Abs, Min, Max, Clamp, Lerp, Floor, Ceil, Round, Sqrt, Sin, Cos, Tan, Atan2, Pow, Mod, Sign, Random
};
struct MathEntry {
    const char* name;
    MathFn fn;
    int arity;
};
constexpr MathEntry kMathFunctions[] = {
    {"abs", MathFn::Abs, 1},     {"min", MathFn::Min, 2},   {"max", MathFn::Max, 2},
    {"clamp", MathFn::Clamp, 3}, {"lerp", MathFn::Lerp, 3}, {"floor", MathFn::Floor, 1},
    {"ceil", MathFn::Ceil, 1},   {"round", MathFn::Round, 1}, {"sqrt", MathFn::Sqrt, 1},
    {"sin", MathFn::Sin, 1},     {"cos", MathFn::Cos, 1},   {"tan", MathFn::Tan, 1},
    {"atan2", MathFn::Atan2, 2}, {"pow", MathFn::Pow, 2},   {"mod", MathFn::Mod, 2},
    {"sign", MathFn::Sign, 1},   {"random", MathFn::Random, 0}
};

const MathEntry* mathFunction(const std::string& name) {
    for (const MathEntry& entry : kMathFunctions)
        if (name == entry.name) return &entry;
    return nullptr;
}

// Instance values ride the float value model as NaN-tagged handles (the NaN-boxing technique
// LuaJIT and the JS engines use): a quiet NaN whose payload is the index + 1. The sign bit says
// which heap: positive = instances, negative = interned strings. Arithmetic on one yields NaN,
// so it can never be mistaken for a number.
constexpr uint32_t kPayloadMask = 0x001FFFFFu; // 21 bits of mantissa
constexpr uint32_t kTagMask = 0xFFE00000u;     // sign, exponent and the two tag bits
constexpr uint32_t kInstanceTag = 0x7FC00000u; // quiet NaN
constexpr uint32_t kVecTag = 0x7FE00000u;      // quiet NaN, tag bit set
constexpr uint32_t kStringTag = 0xFFC00000u;   // quiet NaN, sign set
constexpr uint32_t kGroupTag = 0xFFE00000u;    // quiet NaN, sign and tag bit
inline float taggedValue(uint32_t tag, uint32_t index) {
    const uint32_t bits = tag | ((index + 1) & kPayloadMask);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
inline bool taggedIndex(float value, uint32_t tag, uint32_t& index) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    if ((bits & kTagMask) != (tag & kTagMask)) return false;
    if ((bits & kPayloadMask) == 0) return false;
    index = (bits & kPayloadMask) - 1;
    return true;
}
inline float instanceValue(uint32_t index) { return taggedValue(kInstanceTag, index); }
inline bool instanceIndex(float value, uint32_t& index) { return taggedIndex(value, kInstanceTag, index); }
inline float vecValue(uint32_t index) { return taggedValue(kVecTag, index); }
inline bool vecIndex(float value, uint32_t& index) { return taggedIndex(value, kVecTag, index); }
inline float groupValue(uint32_t index) { return taggedValue(kGroupTag, index); }
inline bool groupIndex(float value, uint32_t& index) { return taggedIndex(value, kGroupTag, index); }
inline float stringValue(uint32_t index) { return taggedValue(kStringTag, index); }
inline bool stringIndex(float value, uint32_t& index) { return taggedIndex(value, kStringTag, index); }
// The instance a value holds (null when it is a plain number)
inline AsterInstance* instanceFrom(float value, AsterScriptState& state) {
    uint32_t index = 0;
    if (!instanceIndex(value, index) || index >= state.instances.size()) return nullptr;
    return &state.instances[index];
}
inline AsterVec* vecFrom(float value, AsterScriptState& state) {
    uint32_t index = 0;
    if (!vecIndex(value, index) || index >= state.vectors.size()) return nullptr;
    return &state.vectors[index];
}
inline std::vector<float>* groupFrom(float value, AsterScriptState& state) {
    uint32_t index = 0;
    if (!groupIndex(value, index) || index >= state.groups.size()) return nullptr;
    return &state.groups[index];
}
constexpr const char* kConstantGroup = "This group is a constant and cannot be changed.";
inline bool constantGroup(float value, const AsterScriptState& state) {
    uint32_t index = 0;
    return groupIndex(value, index) && state.constantGroups.contains(index);
}

// Interned string values: equal text is the same handle, so equality is a handle comparison.
inline float makeString(AsterScriptState& state, const std::string& text) {
    const auto found = state.stringIds.find(text);
    if (found != state.stringIds.end()) return stringValue(found->second);
    const uint32_t index = static_cast<uint32_t>(state.strings.size());
    state.stringIds.emplace(text, index);
    state.strings.push_back(text);
    return stringValue(index);
}
inline std::string textOf(AsterScriptState& state, float value) {
    uint32_t index = 0;
    if (stringIndex(value, index)) return index < state.strings.size() ? state.strings[index] : std::string();
    if (instanceIndex(value, index)) return "<instance>";
    if (vecIndex(value, index)) {
        if (index >= state.vectors.size()) return "<vec>";
        const AsterVec& vector = state.vectors[index];
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "(%g, %g, %g)", vector.x, vector.y, vector.z);
        return buffer;
    }
    if (groupIndex(value, index)) {
        if (index >= state.groups.size()) return "<group>";
        std::string text = "[";
        for (const float element : state.groups[index]) {
            if (text.size() > 1) text += ", ";
            text += textOf(state, element);
        }
        return text + "]";
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%g", value);
    return buffer;
}
// Lexicographic order of two string values (false when either is not a string)
inline bool stringCompare(AsterScriptState& state, float left, float right, int& order) {
    uint32_t li = 0, ri = 0;
    if (!stringIndex(left, li) || !stringIndex(right, ri)) return false;
    if (li >= state.strings.size() || ri >= state.strings.size()) return false;
    const std::string& a = state.strings[li];
    const std::string& b = state.strings[ri];
    order = a < b ? -1 : a > b ? 1 : 0;
    return true;
}
// Text, vectors, groups and instances are neither true nor false: `if (name)` is a mistake, not a yes.
constexpr const char* kNotTruth =
    "Expected true, false or a number here, not text, a vector, a group or an instance (compare it: name != \"\").";
inline bool plainNumber(float value) {
    uint32_t index = 0;
    return !instanceIndex(value, index) && !stringIndex(value, index) && !vecIndex(value, index) &&
           !groupIndex(value, index);
}
// Equality of tagged values; false (the caller compares numbers) when neither side is tagged.
inline bool taggedEqual(float left, float right, bool& equal) {
    uint32_t li = 0, ri = 0;
    if (instanceIndex(left, li)) {
        equal = instanceIndex(right, ri) && li == ri;
        return true;
    }
    if (stringIndex(left, li)) {
        equal = stringIndex(right, ri) && li == ri;
        return true;
    }
    if (vecIndex(left, li)) {
        equal = vecIndex(right, ri) && li == ri;
        return true;
    }
    if (groupIndex(left, li)) {
        equal = groupIndex(right, ri) && li == ri;
        return true;
    }
    if (instanceIndex(right, ri) || stringIndex(right, ri) || vecIndex(right, ri) || groupIndex(right, ri)) {
        equal = false;
        return true;
    }
    return false;
}

struct Instruction {
    Op op;
    size_t line;
    std::string name;
    float value = 0;
    size_t target = 0;
    AsterLogLevel level = AsterLogLevel::Log;
    std::string objectField;
    std::string importTarget;
};

struct AsterProgram {
    struct Member {
        enum class Kind { Variable, Function, Class };
        Kind kind;
        bool isPublic;
        bool abstract = false; // an interface method: a signature with no body
        bool constant = false; // a const variable: only its declaration sets it
        float initial = 0.0f;
        AsterValueType type = AsterValueType::Float; // a variable's declared type
        std::vector<std::string> params; // a function's parameter names (floats)
        std::vector<AsterValueType> paramTypes; // ... and their declared types
        std::vector<std::string> paramClasses; // ... and their class names ("" = a plain value)
        std::vector<Instruction> code;
    };
    struct Import {
        std::string script, member, target;
        size_t line;
    };
    struct Class {
        std::string name;
        std::string parent; // "" = no base class
        bool interfaceType = false;
        bool valueType = false; // a struct: stored values are copied
        std::vector<std::string> interfaces; // the interfaces a class implements
        std::vector<std::string> fields;
        std::vector<float> defaults;
        std::vector<std::string> methods;
        // A class of a module, whose objects the host keeps (AsterFunctionRule)
        std::string host;                                          // "Ui.Text" ("" = a script's class)
        std::string shared;                                        // an object of it the module always has
        std::vector<std::string> readOnly;                         // fields scripts cannot write
        std::unordered_map<std::string, std::pair<int, int>> args; // how many values its methods take
    };
    std::filesystem::path path;
    std::array<std::vector<Instruction>, 5> code;
    std::array<bool, 5> callbacks{};
    std::vector<AsterExposedField> fields;
    std::vector<AsterAssignment> assignments;
    std::vector<std::string> modules;
    std::string source;
    AsterBlockEnds blockEnds;
    std::vector<AsterState> states;
    std::vector<AsterTransition> transitions;
    std::vector<std::vector<Instruction>> transitionCode; // each transition's condition (leaves 0 / 1)
    std::vector<AsterClipSlot> clipSlots;
    std::vector<Class> classes;
    // Member initializer expressions, run once by initializeFields (in declaration order)
    std::vector<Instruction> initializers;
    std::unordered_map<std::string, Member> members;
    std::unordered_map<std::string, Import> imports;
};

// A new instance's fields: the parents' defaults first, so a child's default wins.
inline void collectClassFields(const AsterProgram& program, const std::string& className, AsterInstance& instance,
                               int depth = 0) {
    if (depth > 16) return;
    for (const AsterProgram::Class& type : program.classes)
        if (type.name == className) {
            collectClassFields(program, type.parent, instance, depth + 1);
            for (size_t f = 0; f < type.fields.size() && f < type.defaults.size(); ++f)
                instance.fields[type.fields[f]] = type.defaults[f];
            return;
        }
}

// A struct's values are copied when stored (a class's are shared).
inline bool isStructClass(const AsterProgram& program, const std::string& className) {
    for (const AsterProgram::Class& type : program.classes)
        if (type.name == className) return type.valueType;
    return false;
}

const char* asterCallbackName(AsterScriptPhase phase) {
    switch (phase) {
    case AsterScriptPhase::Update: return "on_update";
    case AsterScriptPhase::Enter: return "on_enter";
    case AsterScriptPhase::Exit: return "on_exit";
    case AsterScriptPhase::Marker: return "on_event";
    default: return "on_start";
    }
}

namespace {
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool reservedWord(std::string_view name) {
    constexpr std::string_view words[] = {
        "public", "private", "class", "return", "include", "expose", "state", "transition", "if", "else",
        "while", "for", "break", "continue", "this", "namespace", "enum", "const", "switch", "case", "default", "assert", "super", "interface", "struct", "try", "catch", "throw",
        "on_start", "on_update", "on_enter", "on_exit", "on_event", "deltaTime", "true", "false", "log", "warning", "error", "set_slider", "timer", "timerFinished"
    };
    return std::find(std::begin(words), std::end(words), name) != std::end(words);
}

// Properties checked at compile time (the engine checks values at run time).
bool oneOf(const std::string& name, std::initializer_list<const char*> names) {
    for (const char* candidate : names) if (name == candidate) return true;
    return false;
}

struct AsterParam {
    std::string name;
    AsterValueType type;
    std::string className; // non-empty: an instance of that class
};
struct LocalSlot {
    std::string name;
    int slot;
    AsterValueType type;
    bool constant = false;
};

class Compiler {
public:
    Compiler(std::string source, std::filesystem::path path, std::vector<AsterLogEntry>& output,
             AsterProgram& program, const AsterModuleRules& rules)
        : source_(std::move(source)), path_(std::move(path)), output_(output),
          program_(program), code_(&program.code[0]), rules_(rules) {}

    bool run() {
        while (position_ < source_.size()) {
            skipWhitespaceAndComments();
            if (failed_) return false;
            if (position_ == source_.size()) break;
            if (!statement()) return false;
        }
        for (const auto& [alias, imported] : program_.imports) {
            if (!imported.target.empty() && std::none_of(program_.fields.begin(), program_.fields.end(), [&](const auto& field) {
                return field.type == AsterFieldType::Object && field.name == imported.target;
            })) return fail("Import '" + alias + "' requires an exposed object field named '" + imported.target + "'.", imported.line);
        }
        return true;
    }

private:
    void skipWhitespaceAndComments() {
        for (;;) {
            while (position_ < source_.size() && isSpace(source_[position_])) {
                if (source_[position_++] == '\n') ++line_;
            }
            if (position_ + 1 < source_.size() && source_[position_] == '/' && source_[position_ + 1] == '/') {
                while (position_ < source_.size() && source_[position_] != '\n') ++position_;
                continue;
            }
            if (position_ + 1 < source_.size() && source_[position_] == '/' && source_[position_ + 1] == '*') {
                const size_t startLine = line_;
                position_ += 2;
                bool closed = false;
                while (position_ + 1 < source_.size()) {
                    if (source_[position_] == '\n') ++line_;
                    if (source_[position_] == '*' && source_[position_ + 1] == '/') {
                        position_ += 2;
                        closed = true;
                        break;
                    }
                    ++position_;
                }
                if (!closed) {
                    fail("Unterminated block comment.", startLine);
                    position_ = source_.size();
                    return;
                }
                continue;
            }
            return;
        }
    }

    bool statement() {
        const size_t statementLine = line_;
        const size_t start = position_;
        while (position_ < source_.size() &&
               ((source_[position_] >= 'a' && source_[position_] <= 'z') ||
                (source_[position_] >= 'A' && source_[position_] <= 'Z') ||
                (source_[position_] >= '0' && source_[position_] <= '9') ||
                source_[position_] == '_' || source_[position_] == '.')) ++position_;
        const std::string command = source_.substr(start, position_ - start);
        if (command == "set_slider") return setSliderStatement(statementLine);
        if (command == "timer") return timerStatement(statementLine);
        if (command == "include") return includeStatement(statementLine);
        if (command == "public" || command == "private") {
            spaces();
            if (keywordAtPosition("expose")) { // `public expose` is `expose public`
                position_ += 6;
                return exposeStatement(statementLine, command == "public");
            }
            return memberDeclaration(command == "public", statementLine);
        }
        if (command == "return") return returnStatement(statementLine);
        if (AsterValueType type = AsterValueType::Float; typeWord(command, type)) {
            if (blockDepth_ > 0) return localDeclaration(type, statementLine);
            position_ = start; // a typed member at top level: the member parser reads the type word
            return memberDeclaration(false, statementLine);
        }
        // struct Name { ... } - a class whose values copy (the member parser reads the keyword)
        if (command == "struct") {
            position_ = start;
            return memberDeclaration(false, statementLine);
        }
        // Class name = new Class();  -  an instance variable (a class's static members keep the old path)
        if (isClass(command) && (position_ >= source_.size() || source_[position_] != '.'))
            return instanceDeclaration(command, statementLine);
        if (command == "on_start") return lifecycleBlock(AsterScriptPhase::Start, statementLine);
        if (command == "on_update") return lifecycleBlock(AsterScriptPhase::Update, statementLine);
        if (command == "on_enter") return lifecycleBlock(AsterScriptPhase::Enter, statementLine);
        if (command == "on_exit") return lifecycleBlock(AsterScriptPhase::Exit, statementLine);
        if (command == "on_event") return lifecycleBlock(AsterScriptPhase::Marker, statementLine);
        if (command == "if") return ifStatement(statementLine);
        if (command == "while") return whileStatement(statementLine);
        if (command == "for") return forStatement(statementLine);
        if (command == "break") return loopJumpStatement(statementLine, false);
        if (command == "continue") return loopJumpStatement(statementLine, true);
        if (command == "expose") return exposeStatement(statementLine);
        if (command == "state") return stateStatement(statementLine, start);
        if (command == "transition") return transitionStatement(statementLine, start);
        if (command == "namespace") return namespaceStatement(statementLine);
        if (command == "enum") return enumStatement(statementLine);
        if (command == "interface") return interfaceStatement(statementLine);
        if (command == "const") return constStatement(statementLine, start);
        if (command == "assert") return assertStatement(statementLine);
        if (command == "switch") return switchStatement(statementLine);
        if (command == "try") return tryStatement(statementLine);
        if (command == "throw") return throwStatement(statementLine);
        // group[index] = value;
        if (position_ < source_.size() && source_[position_] == '[') {
            AsterValueType indexed = AsterValueType::Float;
            if (declaredType(command, indexed) && indexed == AsterValueType::Group) {
                if (isConstant(command)) return failConstant(command, statementLine);
                emitReceiverLoad(command, statementLine);
                ++position_;
                spaces();
                if (!expression()) return false;
                spaces();
                if (!take(']')) return fail("Expected ']' after the index.", statementLine);
                spaces();
                if (!take('=')) return fail("Expected '=' after the group index.", statementLine);
                spaces();
                if (!expression()) return false;
                spaces();
                if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
                code_->push_back({Op::GroupSet, statementLine});
                return true;
            }
        }
        spaces();
        if (take('=')) return directAssignment(command, statementLine, start);
        if (source_.compare(position_, 2, "+=") == 0 || source_.compare(position_, 2, "-=") == 0 ||
            source_.compare(position_, 2, "*=") == 0 || source_.compare(position_, 2, "/=") == 0) {
            const char op = source_[position_];
            position_ += 2;
            return compoundAssignment(command, op, statementLine, false);
        }
        if (source_.compare(position_, 2, "++") == 0 || source_.compare(position_, 2, "--") == 0) {
            const char op = source_[position_];
            position_ += 2;
            return compoundAssignment(command, op, statementLine, true);
        }
        if (!blockDepth_ && position_ < source_.size() && source_[position_] == ';' &&
            !command.empty() && command.find('.') == std::string::npos) {
            position_ = start;
            return memberDeclaration(false, statementLine);
        }
        if (command != "log" && command != "warning" && command != "error" && take('(')) {
            if (!call(command)) return false;
            spaces();
            if (!take(';')) return fail("Expected ';' after function call.", statementLine);
            emit(Op::Discard);
            return true;
        }
        AsterLogLevel level;
        if (command == "log") level = AsterLogLevel::Log;
        else if (command == "warning") level = AsterLogLevel::Warning;
        else if (command == "error") level = AsterLogLevel::Error;
        else return fail("Expected log, warning, or error statement.", statementLine);

        spaces();
        if (!take('(')) return fail("Expected '('");
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(')')) return fail("Expected ')'.");
        spaces();
        if (!take(';')) return fail("Expected ';' after statement.");

        code_->push_back({Op::LogValue, statementLine, {}, 0, 0, level});
        return true;
    }

    bool numberLiteral(float& value) {
        spaces();
        const char* begin = source_.data() + position_;
        const auto parsed = std::from_chars(begin, source_.data() + source_.size(), value);
        if (parsed.ec != std::errc{} || !std::isfinite(value)) return false;
        position_ += parsed.ptr - begin;
        spaces();
        return true;
    }

    // The parameters after a function's '(' - float x, int y, Box b - up to and including ')'.
    bool parameterList(std::vector<AsterParam>& params, size_t line) {
        if (!take(')')) {
            for (;;) {
                AsterValueType paramType = AsterValueType::Float;
                std::string paramClass;
                bool paramTyped = false;
                std::string param = identifier();
                if (typeWord(param, paramType)) {
                    paramTyped = true;
                    spaces();
                    param = identifier();
                } else if (!qualifiedTail(param)) {
                    return false;
                } else if (isClass(param)) { // an instance parameter: Box box, Ui.Text text
                    paramClass = param;
                    paramTyped = true;
                    spaces();
                    param = identifier();
                }
                if (param.empty() || reservedWord(param))
                    return fail("Expected a parameter name.", line);
                if (!paramTyped) return fail("Declare the parameter's type: float " + param + ".", line);
                if (std::any_of(params.begin(), params.end(),
                                [&](const AsterParam& value) { return value.name == param; }))
                    return fail("Duplicate parameter '" + param + "'.", line);
                if (params.size() >= 8) return fail("Functions take at most 8 parameters.", line);
                params.push_back({param, paramType, paramClass});
                spaces();
                if (take(',')) { spaces(); continue; }
                if (take(')')) break;
                return fail("Expected ',' or ')' after a parameter.", line);
            }
        }
        spaces();
        return true;
    }

    bool memberDeclaration(bool isPublic, size_t line, const std::string& owner = {}) {
        using Kind = AsterProgram::Member::Kind;
        if (blockDepth_) return fail("Declare public and private members outside callbacks and functions.", line);
        spaces();
        AsterValueType declared = AsterValueType::Float;
        bool typed = false;
        std::string name = identifier();
        const bool constant = name == "const";
        if (constant) {
            spaces();
            name = identifier();
            if (name == "expose") return fail(kConstExposed, line);
        }
        if (typeWord(name, declared)) {
            typed = true;
            spaces();
            name = identifier();
        }
        const bool isStructDecl = name == "struct";
        const bool isClassDecl = name == "class" || isStructDecl;
        if (isClassDecl) {
            if (!owner.empty()) return fail("Nested classes are not supported.", line);
            spaces();
            name = identifier();
        }
        if (name.empty() || reservedWord(name))
            return fail("Expected a variable, function, or class name.", line);
        // A package's class of its own name is the package's alias itself: `include Input;` then Input.Space,
        // not Input.Input.Space
        const bool namesake = isClassDecl && owner.empty() && !packages_.empty() &&
                              namespaceStack_.size() == packages_.back().depth && sameName(name, packages_.back().name);
        const std::string qualified = !owner.empty() ? owner + "." + name :
                                      namespaceStack_.empty() ? name :
                                      namesake ? namespaceStack_.back() : namespaceStack_.back() + "." + name;
        if (moduleAliases_.contains(qualified) || program_.imports.contains(qualified) ||
            std::any_of(program_.fields.begin(), program_.fields.end(), [&](const auto& field) { return field.name == qualified; }))
            return fail("Name '" + qualified + "' is already in use.", line);
        spaces();
        const bool isFunction = !isClassDecl && take('(');
        if (constant && (isClassDecl || isFunction))
            return fail(std::string("const is for variables, not for a ") + (isClassDecl ? "class." : "function."), line);
        if (!owner.empty() && !isFunction)
            if (const std::string parent = parentOf(owner);
                hasField(parent, name) && constantField(parent, name) != constant)
                return fail("'" + name + "' is " + (constant ? "not const" : "const") + " in the parent class '" + parent +
                            "': declare it the same way here.", line);
        auto [entry, inserted] = program_.members.try_emplace(qualified, AsterProgram::Member{
            isClassDecl ? Kind::Class : isFunction ? Kind::Function : Kind::Variable, isPublic});
        if (!inserted) return fail("Duplicate member '" + qualified + "'.", line);
        if (isClassDecl) {
            program_.classes.push_back({qualified});
            if (isStructDecl) program_.classes.back().valueType = true;
            spaces();
            if (take(':')) { // class Child : Parent, Interface
                bool sawInterface = false;
                for (;;) {
                    spaces();
                    std::string base = identifier();
                    while (!base.empty() && position_ < source_.size() && source_[position_] == '.') {
                        ++position_;
                        base += "." + identifier();
                    }
                    if (!isClass(base)) return fail("Unknown parent class or interface '" + base + "'.", line);
                    if (hostClass(base)) return fail("'" + base + "' cannot be a parent class: keep one as a field's value instead.", line);
                    if (base == qualified) return fail("A class cannot inherit from itself.", line);
                    if (isInterface(base)) {
                        sawInterface = true;
                        program_.classes.back().interfaces.push_back(base);
                    } else if (program_.classes.back().parent.empty() && !sawInterface) {
                        program_.classes.back().parent = base;
                    } else {
                        return fail("One parent class comes first; interfaces follow it.", line);
                    }
                    spaces();
                    if (!take(',')) break;
                }
                spaces();
            }
            if (!take('{')) return fail("Expected '{' after class name.", line);
            while (true) {
                skipWhitespaceAndComments();
                if (failed_) return false;
                if (take('}')) {
                    spaces();
                    take(';');
                    return checkInterfaces(qualified, line);
                }
                const size_t memberLine = line_;
                const size_t start = position_;
                const auto visibility = identifier();
                if (visibility != "public" && visibility != "private") position_ = start;
                if (!memberDeclaration(visibility == "public", memberLine, qualified)) return false;
            }
        }
        if (isFunction) {
            spaces();
            std::vector<AsterParam> params;
            if (!parameterList(params, line)) return false;
            spaces();
            if (!take('{')) return fail("Expected '{' to begin function.", line);
            if (!owner.empty()) {
                AsterProgram::Class* type = findClass(owner);
                if (type) type->methods.push_back(name);
            }
            for (const AsterParam& param : params) {
                entry->second.params.push_back(param.name);
                entry->second.paramTypes.push_back(param.type);
                entry->second.paramClasses.push_back(param.className);
            }
            code_ = &entry->second.code;
            inFunction_ = true;
            returnsBool_ = typed && declared == AsterValueType::Bool;
            std::vector<AsterParam> scopeParams;
            if (!owner.empty()) scopeParams.push_back({"this", AsterValueType::Float, owner});
            scopeParams.insert(scopeParams.end(), params.begin(), params.end());
            functionParams_.push_back(std::move(scopeParams));
            localScopes_.clear();
            instanceScopes_.clear();
            classStack_.push_back(owner);
            localSlots_ = static_cast<int>(functionParams_.back().size());
            const bool ok = parseBlock(line);
            classStack_.pop_back();
            localScopes_.clear();
            instanceScopes_.clear();
            localSlots_ = 0;
            functionParams_.pop_back();
            inFunction_ = false;
            returnsBool_ = false;
            code_ = &program_.code[0];
            return ok;
        }
        if (!typed && !constant) return fail("Declare the variable's type: float " + qualified + " = ...; or int ...", line);
        spaces();
        const bool hasValue = take('=');
        if (constant && !hasValue) return fail("A constant needs a value: const " + name + " = ...;", line);
        spaces();
        if (!typed && !constantType(name, declared, line)) return false;
        entry->second.type = declared;
        entry->second.constant = constant;
        if (hasValue) {
            if (!owner.empty()) {
                // Class fields keep a literal default: every instance copies it.
                float initial = 0.0f;
                if (!plainValue(initial))
                    return fail("A class field's default is a number, true or false (instances copy it).", line);
                entry->second.initial = declared == AsterValueType::Int ? std::trunc(initial) :
                                        declared == AsterValueType::Bool ? (initial != 0.0f ? 1.0f : 0.0f) : initial;
            } else {
                // Any expression: it runs once when Play starts (initializeFields), in order.
                std::vector<Instruction>* saved = code_;
                code_ = &program_.initializers;
                if (!expression()) return false;
                convertTo(declared);
                if (constant) makeConstant(line);
                code_->push_back({Op::Store, line, qualified, 1.0f}); // 1 = its declaration
                code_ = saved;
            }
        }
        if (!owner.empty()) {
            if (AsterProgram::Class* type = findClass(owner)) {
                type->fields.push_back(name);
                type->defaults.push_back(entry->second.initial);
            }
        }
        return take(';') || fail("Expected ';' after variable declaration.", line);
    }

    // namespace mygame.hud { ...definitions... }   (reopening merges, like C++)
    bool namespaceStatement(size_t statementLine) {
        if (blockDepth_) return fail("Namespaces are declared at the top level.", statementLine);
        spaces();
        std::string name;
        for (;;) {
            const std::string part = identifier();
            if (part.empty() || reservedWord(part)) return fail("Expected a namespace name.", statementLine);
            name += (name.empty() ? "" : ".") + part;
            spaces();
            if (!take('.')) break;
            spaces();
        }
        if (!take('{')) return fail("Expected '{' after the namespace name.", statementLine);
        namespaceStack_.push_back(namespaceStack_.empty() ? name : namespaceStack_.back() + "." + name);
        while (true) {
            skipWhitespaceAndComments();
            if (failed_) return false;
            if (take('}')) break;
            const size_t memberLine = line_;
            const size_t start = position_;
            const auto visibility = identifier();
            if (visibility != "public" && visibility != "private") position_ = start;
            if (!memberDeclaration(visibility == "public", memberLine)) return false;
        }
        namespaceStack_.pop_back();
        spaces();
        take(';');
        return true;
    }

    // interface Name { method(float arg); ... }   a contract a class implements
    bool interfaceStatement(size_t statementLine) {
        if (blockDepth_) return fail("Interfaces are declared at the top level.", statementLine);
        spaces();
        const std::string name = identifier();
        if (name.empty() || reservedWord(name)) return fail("Expected an interface name.", statementLine);
        const std::string qualified = namespaceStack_.empty() ? name : namespaceStack_.back() + "." + name;
        if (program_.members.contains(qualified)) return fail("Name '" + qualified + "' is already in use.", statementLine);
        program_.members.try_emplace(qualified, AsterProgram::Member{AsterProgram::Member::Kind::Class, true});
        program_.classes.push_back({qualified});
        program_.classes.back().interfaceType = true;
        spaces();
        if (!take('{')) return fail("Expected '{' after the interface name.", statementLine);
        while (true) {
            skipWhitespaceAndComments();
            if (failed_) return false;
            if (take('}')) break;
            const size_t memberLine = line_;
            spaces();
            const std::string method = identifier();
            if (method.empty() || reservedWord(method)) return fail("Expected a method name.", memberLine);
            const std::string function = qualified + "." + method;
            if (program_.members.contains(function)) return fail("Duplicate method '" + function + "'.", memberLine);
            if (!take('(')) return fail("Expected '(' after " + method + ".", memberLine);
            std::vector<AsterParam> params;
            if (!parameterList(params, memberLine)) return false;
            if (!take(';')) return fail("Expected ';' after the interface method.", memberLine);
            auto [entry, inserted] = program_.members.try_emplace(function,
                AsterProgram::Member{AsterProgram::Member::Kind::Function, true});
            entry->second.abstract = true;
            for (const AsterParam& param : params) {
                entry->second.params.push_back(param.name);
                entry->second.paramTypes.push_back(param.type);
                entry->second.paramClasses.push_back(param.className);
            }
            if (AsterProgram::Class* type = findClass(qualified)) type->methods.push_back(method);
        }
        spaces();
        take(';');
        return true;
    }

    // enum Name { A, B = 5, C }   - compile-time constants, read as Name.A
    bool enumStatement(size_t statementLine) {
        if (blockDepth_) return fail("Enums are declared at the top level.", statementLine);
        spaces();
        const std::string name = identifier();
        if (name.empty() || reservedWord(name)) return fail("Expected an enum name.", statementLine);
        spaces();
        if (!take('{')) return fail("Expected '{' after the enum name.", statementLine);
        float next = 0.0f;
        for (;;) {
            skipWhitespaceAndComments();
            if (failed_) return false;
            if (take('}')) break;
            const size_t memberLine = line_;
            const std::string member = identifier();
            if (member.empty() || reservedWord(member)) return fail("Expected an enum value name.", memberLine);
            spaces();
            if (take('=')) {
                spaces();
                if (!numberLiteral(next)) return fail("Expected a numeric enum value.", memberLine);
            }
            const std::string qualified = name + "." + member;
            if (enumValues_.contains(qualified))
                return fail("Duplicate enum value '" + qualified + "'.", memberLine);
            enumValues_.emplace(qualified, next);
            next += 1.0f;
            spaces();
            if (take(',')) continue;
            if (take('}')) break;
            return fail("Expected ',' or '}' after an enum value.", memberLine);
        }
        spaces();
        take(';');
        return true;
    }

    // const [type] name = expression;   a variable only its declaration sets: a member, or a local in a block
    bool constStatement(size_t statementLine, size_t statementStart) {
        spaces();
        const size_t start = position_;
        std::string word = identifier();
        if (!qualifiedTail(word)) return false;
        if (isClass(word)) return instanceDeclaration(word, statementLine, true);
        position_ = start;
        if (!blockDepth_) {
            position_ = statementStart; // the member parser reads the keyword
            return memberDeclaration(false, statementLine);
        }
        AsterValueType type = AsterValueType::Float;
        const bool typed = typeWord(identifier(), type);
        if (!typed) position_ = start;
        return localDeclaration(type, statementLine, true, typed);
    }

    // The type a constant takes from its value (written next) when it is declared without one
    bool constantType(const std::string& name, AsterValueType& type, size_t line) {
        type = AsterValueType::Float;
        if (keywordAtPosition("new"))
            return fail("Write the constant's class: const Name " + name + " = new Name();", line);
        if (keywordAtPosition("true") || keywordAtPosition("false")) type = AsterValueType::Bool;
        else if (position_ < source_.size() && source_[position_] == '"') type = AsterValueType::String;
        else {
            const size_t start = position_;
            const std::string word = identifier();
            spaces();
            const char next = position_ < source_.size() ? source_[position_] : ';';
            position_ = start;
            AsterValueType held = AsterValueType::Float;
            if (next == '(') type = word == "vec" ? AsterValueType::Vec : word == "group" ? AsterValueType::Group : type;
            else if (next != '.' && next != '[' && declaredType(word, held) && // numbers of any kind stay plain numbers
                     held != AsterValueType::Int && held != AsterValueType::Bool) type = held;
        }
        return true;
    }

    // Locks the value a constant is about to hold. A vector or group another name may share is copied first.
    void makeConstant(size_t line) {
        const Op last = code_->empty() ? Op::Load : code_->back().op;
        const bool fresh = last == Op::MakeVec || last == Op::CopyValue;
        code_->push_back({Op::MakeConstant, line, {}, fresh ? 0.0f : 1.0f});
    }

    bool constantField(const std::string& className, const std::string& field) {
        for (std::string name = className; !name.empty(); name = parentOf(name)) {
            const auto member = program_.members.find(name + "." + field);
            if (member != program_.members.end() && member->second.kind == AsterProgram::Member::Kind::Variable)
                return member->second.constant;
        }
        return false;
    }

    // Is this target of an assignment, as written (`x`, `v.x`, `door.width`, `Input.Space`), a constant?
    bool isConstant(const std::string& name) {
        for (auto scope = localScopes_.rbegin(); scope != localScopes_.rend(); ++scope)
            for (auto entry = scope->rbegin(); entry != scope->rend(); ++entry)
                if (entry->name == name) return entry->constant;
        if (parameterIndex(name) >= 0) return false;
        if (enumValues_.contains(name)) return true;
        const size_t dot = name.find('.');
        if (dot == std::string::npos) {
            if (!classStack_.empty() && hasField(classStack_.back(), name)) return constantField(classStack_.back(), name);
            if (constantInstances_.contains(name)) return true;
        } else {
            const std::string base = name.substr(0, dot);
            if (const std::string type = instanceClass(base); !type.empty())
                return constantField(type, name.substr(dot + 1)) || (isStructName(type) && isConstant(base));
            AsterValueType held = AsterValueType::Float;
            if (declaredType(base, held) && held == AsterValueType::Vec) return isConstant(base);
        }
        const auto member = program_.members.find(name);
        return member != program_.members.end() && member->second.constant;
    }

    bool failConstant(const std::string& name, size_t line) {
        return fail("'" + name + "' is a constant and cannot be changed.", line);
    }

    // assert (condition);   stops the callback when it does not hold
    bool assertStatement(size_t statementLine) {
        std::string text;
        AsterSpan span;
        if (!condition("assert", statementLine, text, span)) return false;
        spaces();
        if (!take(';')) return fail("Expected ';' after assert.", statementLine);
        code_->push_back({Op::Assert, statementLine, std::move(text)});
        return true;
    }

    // switch (value) { case expression { ... } default { ... } }   - no fallthrough
    bool switchStatement(size_t statementLine) {
        spaces();
        if (!take('(')) return fail("Expected '(' after switch.", statementLine);
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(')')) return fail("Expected ')' after the switch value.", statementLine);
        localScopes_.emplace_back(); // the tested value, kept in a hidden slot
        const int slot = localSlots_++;
        localScopes_.back().push_back({"$switch", slot, AsterValueType::Float});
        code_->push_back({Op::DeclareLocal, statementLine, {}, static_cast<float>(slot)});
        spaces();
        if (!take('{')) return fail("Expected '{' after switch.", statementLine);
        std::vector<size_t> endJumps;
        bool seenDefault = false;
        for (;;) {
            skipWhitespaceAndComments();
            if (failed_) return false;
            if (take('}')) break;
            const size_t labelLine = line_;
            const std::string label = identifier();
            if (label == "case") {
                if (seenDefault) return fail("A case cannot follow default.", labelLine);
                spaces();
                if (!expression()) return false;
                code_->push_back({Op::LoadSlot, labelLine, {}, static_cast<float>(slot)});
                emit(Op::Equal);
                const size_t next = emit(Op::JumpIfFalse);
                spaces();
                if (!take('{')) return fail("Expected '{' after the case value.", labelLine);
                if (!parseBlock(labelLine)) return false;
                endJumps.push_back(emit(Op::Jump));
                (*code_)[next].target = code_->size();
            } else if (label == "default") {
                if (seenDefault) return fail("Duplicate default.", labelLine);
                seenDefault = true;
                spaces();
                if (!take('{')) return fail("Expected '{' after default.", labelLine);
                if (!parseBlock(labelLine)) return false;
                endJumps.push_back(emit(Op::Jump));
            } else {
                return fail("Expected case, default or '}'.", labelLine);
            }
        }
        for (const size_t jump : endJumps) (*code_)[jump].target = code_->size();
        localScopes_.pop_back();
        return true;
    }

    // try { ... } catch (message) { ... }
    bool tryStatement(size_t statementLine) {
        spaces();
        if (!take('{')) return fail("Expected '{' after try.", statementLine);
        const size_t begin = emit(Op::TryBegin);
        ++handlerDepth_;
        if (!parseBlock(statementLine)) return false;
        --handlerDepth_;
        emit(Op::TryEnd);
        const size_t skip = emit(Op::Jump);
        (*code_)[begin].target = code_->size();
        spaces();
        if (!keywordAtPosition("catch")) return fail("Expected catch after the try block.", statementLine);
        position_ += 5;
        spaces();
        if (!take('(')) return fail("Expected '(message)' after catch.", statementLine);
        spaces();
        const std::string name = identifier();
        if (name.empty() || reservedWord(name))
            return fail("Expected a name to bind the error message to.", statementLine);
        spaces();
        if (!take(')')) return fail("Expected ')' after the catch name.", statementLine);
        spaces();
        if (!take('{')) return fail("Expected '{' after catch.", statementLine);
        // The runtime pushed the message: declare it as a string local for the catch block.
        localScopes_.emplace_back();
        const int slot = localSlots_++;
        localScopes_.back().push_back({name, slot, AsterValueType::String});
        code_->push_back({Op::DeclareLocal, statementLine, {}, static_cast<float>(slot)});
        const bool ok = parseBlock(statementLine);
        localScopes_.pop_back();
        if (!ok) return false;
        (*code_)[skip].target = code_->size();
        return true;
    }

    // throw expression;   raises a script error the nearest catch can take
    bool throwStatement(size_t statementLine) {
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(';')) return fail("Expected ';' after throw.", statementLine);
        emit(Op::Throw);
        return true;
    }

    bool returnStatement(size_t line) {
        if (!inFunction_) return fail("return can only be used inside a function.", line);
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(';')) return fail(std::string("Expected ';' after return (found '") +
                                    source_.substr(position_, 16) + "').", line);
        if (returnsBool_) emit(Op::Truth);
        emit(Op::Return);
        return true;
    }

    // float name [= expression]; or int name [= expression];   a local of the callback / function
    bool localDeclaration(AsterValueType type, size_t statementLine, bool constant = false, bool typed = true) {
        if (blockDepth_ == 0 || localScopes_.empty())
            return fail("A typed variable declares a local inside a callback or function.", statementLine);
        spaces();
        const std::string name = identifier();
        if (name.empty() || reservedWord(name))
            return fail("Expected a local variable name.", statementLine);
        for (const LocalSlot& existing : localScopes_.back())
            if (existing.name == name) return fail("Duplicate local variable '" + name + "'.", statementLine);
        const int slot = localSlots_++;
        localScopes_.back().push_back({name, slot, type, constant});
        spaces();
        if (take('=')) {
            spaces();
            if (!typed) {
                if (!constantType(name, type, statementLine)) return false;
                localScopes_.back().back().type = type;
            }
            if (!expression()) return false;
        } else if (constant) {
            return fail("A constant needs a value: const " + name + " = ...;", statementLine);
        } else {
            code_->push_back({Op::Literal, line_, {}, 0.0f});
        }
        convertTo(type);
        spaces();
        if (!take(';')) return fail("Expected ';' after the local variable.", statementLine);
        if (constant) makeConstant(statementLine);
        code_->push_back({Op::DeclareLocal, statementLine, {}, static_cast<float>(slot)});
        return true;
    }

    // Class name = new Class();   an instance variable, at top level or block scoped
    bool instanceDeclaration(const std::string& className, size_t statementLine, bool constant = false) {
        spaces();
        const std::string name = identifier();
        if (name.empty() || reservedWord(name)) return fail("Expected an instance name.", statementLine);
        if (!instanceClass(name).empty() || slotIndex(name) >= 0 || program_.members.contains(name) ||
            program_.imports.contains(name) || moduleAliases_.contains(name))
            return fail("'" + name + "' is already in use.", statementLine);
        spaces();
        if (!take('=')) return fail("Expected '= new " + className + "()' or an expression.", statementLine);
        spaces();
        if (keywordAtPosition("new")) {
            position_ += 3;
            spaces();
            std::string made;
            for (;;) {
                const std::string part = identifier();
                if (part.empty()) break;
                made += (made.empty() ? "" : ".") + part;
                if (!take('.')) break;
            }
            if (isInterface(made))
                return fail("An interface cannot be created: use a class that implements it.", statementLine);
            if (!className.empty() && isInterface(className) && !implements(made, className))
                return fail("'" + made + "' does not implement '" + className + "'.", statementLine);
            if (!className.empty() && !isInterface(className) && !isInterface(made) && made != className &&
                !isDerived(made, className))
                return fail("'" + made + "' is not a '" + className + "'.", statementLine);
            spaces();
            if (!take('(')) return fail("Expected '(' after new " + made + ".", statementLine);
            spaces();
            if (const AsterProgram::Class* type = hostClass(made)) {
                const auto wanted = type->args.find("new");
                if (wanted == type->args.end())
                    return fail("'" + made + "' cannot be created" +
                                (type->shared.empty() ? "." : ": there is one already, " + type->shared + "."), statementLine);
                const std::pair<int, int> range = wanted->second;
                size_t arguments = 0;
                if (!argumentList(nullptr, arguments) || !argumentCount("new " + made, range, arguments)) return false;
                code_->push_back({Op::NewHostObject, statementLine, made, static_cast<float>(arguments)});
            } else {
                if (!take(')')) return fail("Classes are created with no arguments yet.", statementLine);
                code_->push_back({Op::NewInstance, statementLine, made});
            }
        } else if (!expression()) {
            return false;
        }
        spaces();
        if (!take(';')) return fail("Expected ';' after the instance declaration.", statementLine);
        if (isStructName(className)) { // structs are values: a constant one keeps its fields too
            code_->push_back({Op::CopyValue, statementLine});
            if (constant) makeConstant(statementLine);
        }
        if (blockDepth_ > 0 && !instanceScopes_.empty()) {
            const int slot = localSlots_++;
            localScopes_.back().push_back({name, slot, AsterValueType::Float, constant});
            instanceScopes_.back()[name] = className;
            code_->push_back({Op::DeclareLocal, statementLine, {}, static_cast<float>(slot)});
        } else {
            instanceMembers_[name] = className;
            if (constant) constantInstances_.insert(name);
            code_->push_back({Op::Store, statementLine, name});
        }
        return true;
    }

    bool exposeStatement(size_t statementLine, bool isPublic = false) {
        if (blockDepth_) return fail("Exposed fields must be declared at top level.", statementLine);
        spaces();
        std::string type = identifier(); spaces();
        if (type == "public" || type == "private") {
            isPublic = type == "public";
            type = identifier();
            spaces();
        }
        if (type == "const") return fail(kConstExposed, statementLine);
        while (take('.')) type += "." + identifier();
        const AsterProgram::Class* host = hostClass(type); // expose Ui.Text title;
        spaces();
        const std::string name = identifier();
        if (!host && type.find('.') != std::string::npos)
            return fail("There is no '" + type + "' to expose (is its module included?).", statementLine);
        if ((!host && type != "float" && type != "bool" && type != "string" && type != "object" && type != "clip") || name.empty())
            return fail("Expected 'expose float name', 'expose bool name', 'expose string name', 'expose object name' "
                        "or 'expose clip name'.", statementLine);
        // An import hands over one number: text and references belong to the script that holds them
        if (isPublic && type != "float" && type != "bool")
            return fail("Only float and bool fields can be public.", statementLine);
        if (moduleAliases_.contains(name) || program_.imports.contains(name) || program_.members.contains(name))
            return fail("'" + name + "' is already in use.", statementLine);
        for (const auto& field : program_.fields) if (field.name == name) return fail("Duplicate exposed field '" + name + "'.", statementLine);
        float value = 0.0f;
        std::string text;
        spaces();
        if (take('=')) {
            if (type == "string") {
                spaces();
                if (!quotedText(statementLine, text)) return false;
                spaces();
            } else {
                if (type != "float" && type != "bool")
                    return fail(host ? "'" + name + "' is chosen in the editor: 'expose " + type + " " + name + ";' takes no value." :
                                       std::string("Object and clip fields cannot have a numeric default."), statementLine);
                if (!plainValue(value))
                    return fail(type == "bool" ? "Expected true or false." : "Expected a finite numeric default.",
                                statementLine);
                if (type == "bool") value = value != 0.0f ? 1.0f : 0.0f;
            }
        }
        if (!take(';')) return fail("Expected ';' after exposed field.", statementLine);
        program_.fields.push_back({name, type == "float" ? AsterFieldType::Float :
                                         type == "bool" ? AsterFieldType::Bool :
                                         type == "string" ? AsterFieldType::String :
                                         type == "object" ? AsterFieldType::Object :
                                         host ? AsterFieldType::HostObject : AsterFieldType::Clip, value,
                                   host ? host->host : std::move(text), isPublic});
        if (host) instanceMembers_[name] = type; // from here on it is used like one the script made
        return true;
    }

    bool lifecycleBlock(AsterScriptPhase phase, size_t statementLine) {
        spaces();
        if (phase == AsterScriptPhase::Update) {
            if (!take('(')) return fail("Expected '(deltaTime)' after on_update.", statementLine);
            spaces();
            if (source_.compare(position_, 9, "deltaTime") != 0)
                return fail("on_update currently accepts deltaTime.", statementLine);
            position_ += 9;
            spaces();
            if (!take(')')) return fail("Expected ')' after deltaTime.", statementLine);
            spaces();
        }
        if (phase == AsterScriptPhase::Marker) {
            if (!take('(')) return fail("Expected '(value)' after on_event.", statementLine);
            spaces();
            if (source_.compare(position_, 5, "value") != 0)
                return fail("on_event's first parameter is value.", statementLine);
            position_ += 5;
            markerParams_ = {"value"};
            spaces();
            if (take(',')) {
                spaces();
                if (source_.compare(position_, 5, "extra") != 0)
                    return fail("on_event's second parameter is extra.", statementLine);
                position_ += 5;
                markerParams_.push_back("extra");
                spaces();
            }
            if (!take(')')) return fail("Expected ')' after the on_event parameters.", statementLine);
            spaces();
        }
        if (!take('{')) return fail("Expected '{' to begin callback.", statementLine);
        if (blockDepth_) return fail("Callbacks must be at top level.", statementLine);
        phase_ = phase;
        code_ = &program_.code[static_cast<size_t>(phase)];
        localScopes_.clear();
        instanceScopes_.clear();
        localSlots_ = 0;
        const bool ok = parseBlock(statementLine);
        localScopes_.clear();
        instanceScopes_.clear();
        localSlots_ = 0;
        code_ = &program_.code[0];
        phase_ = AsterScriptPhase::Start;
        markerParams_.clear();
        if (ok) {
            program_.callbacks[static_cast<size_t>(phase)] = true;
            if (phase == AsterScriptPhase::Start) program_.blockEnds.start = position_ - 1;
            if (phase == AsterScriptPhase::Update) program_.blockEnds.update = position_ - 1;
        }
        return ok;
    }

    // A declaration type word: float, int, bool, string, vec, group or object
    static bool typeWord(const std::string& word, AsterValueType& type) {
        if (word == "float") type = AsterValueType::Float;
        else if (word == "int") type = AsterValueType::Int;
        else if (word == "bool") type = AsterValueType::Bool;
        else if (word == "string") type = AsterValueType::String;
        else if (word == "vec") type = AsterValueType::Vec;
        else if (word == "group") type = AsterValueType::Group;
        else if (word == "object") type = AsterValueType::Object;
        else return false;
        return true;
    }

    // What a declared type does to a value stored in it: an int drops the fraction, a bool becomes 1 or 0.
    void convertTo(AsterValueType type) {
        if (type == AsterValueType::Int) emit(Op::Truncate);
        else if (type == AsterValueType::Bool) emit(Op::Truth);
    }

    // A default written in place: a number, true or false.
    bool plainValue(float& value) {
        spaces();
        for (const char* word : {"true", "false"})
            if (keywordAtPosition(word)) {
                position_ += std::char_traits<char>::length(word);
                value = word[0] == 't' ? 1.0f : 0.0f;
                spaces();
                return true;
            }
        return numberLiteral(value);
    }

    // "( expression )", true when it is not 0: `condition` gets the source text (the Animation Graph shows it).
    bool condition(const char* what, size_t statementLine, std::string& condition, AsterSpan& conditionSpan) {
        spaces();
        if (!take('(')) return fail(std::string("Expected '(' after ") + what + ".", statementLine);
        spaces();
        const size_t conditionStart = position_;
        if (!expression()) return false;
        condition = trimmed(source_.substr(conditionStart, position_ - conditionStart));
        conditionSpan = trimmedSpan(conditionStart, position_);
        spaces();
        if (!take(')')) return fail(std::string("Expected ')' after ") + what + " condition.", statementLine);
        return true;
    }

    std::string identifier() {
        const size_t start = position_;
        if (position_ < source_.size() && (std::isalpha(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_')) {
            ++position_;
            while (position_ < source_.size() && (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_')) ++position_;
        }
        return source_.substr(start, position_ - start);
    }

    // "..." with \n, \\ and \" escapes (the opening quote is consumed here).
    bool quotedText(size_t line, std::string& text) {
        if (!take('"')) return fail(std::string("Expected a quoted string (at '") + source_.substr(position_, 12) + "').", line);
        while (position_ < source_.size() && source_[position_] != '"') {
            char c = source_[position_++];
            if (c == '\n') return fail("String values cannot span lines.", line);
            if (c == '\\') {
                if (position_ == source_.size()) return fail("Unterminated escape sequence.", line);
                c = source_[position_++];
                if (c == 'n') c = '\n';
                else if (c != '\\' && c != '"') return fail("Unsupported string escape.", line);
            }
            text.push_back(c);
        }
        if (!take('"')) return fail("Unterminated string.", line);
        return true;
    }

    int stateIndex(const std::string& name) const {
        for (size_t i = 0; i < program_.states.size(); ++i)
            if (program_.states[i].name == name) return static_cast<int>(i);
        return -1;
    }

    // state Name = clipField;   or   state Name = locomotion;
    bool stateStatement(size_t statementLine, size_t statementStart) {
        if (blockDepth_) return fail("States must be declared at top level.", statementLine);
        spaces();
        const std::string name = identifier();
        if (name.empty()) return fail("Expected a state name after 'state'.", statementLine);
        if (name == "any" || name == "locomotion") return fail("'" + name + "' cannot be a state name.", statementLine);
        if (stateIndex(name) >= 0) return fail("Duplicate state '" + name + "'.", statementLine);
        spaces();
        if (!take('=')) return fail("Expected 'state " + name + " = clipField;' or 'state " + name + " = locomotion;'.", statementLine);
        spaces();
        std::string clip = identifier();
        if (clip.empty()) return fail("Expected a clip field or 'locomotion' after '='.", statementLine);
        if (clip == "locomotion") clip.clear();
        else {
            if (!isClipField(clip))
                return fail("'" + clip + "' is not a clip field: declare 'expose clip " + clip + ";' before the state.", statementLine);
            for (const auto& other : program_.states)
                if (other.clip == clip) return fail("Clip '" + clip + "' already plays in state '" + other.name + "'.", statementLine);
            for (const auto& t : program_.transitions)
                if (t.clip == clip) return fail("Clip '" + clip + "' plays on the transition on line " + std::to_string(t.line) +
                                                "; a state needs a clip of its own.", statementLine);
            for (const auto& a : program_.assignments)
                if (a.target == clip + ".weight" || a.target == clip + ".fade")
                    return fail(a.target + " is set on line " + std::to_string(a.line) + ", but state '" + name +
                                "' controls it; use transitions instead.", statementLine);
        }
        spaces();
        if (!take(';')) return fail("Expected ';' after state.", statementLine);
        program_.states.push_back({name, clip, statementLine, {statementStart, position_}});
        return true;
    }

    // transition From -> To when (condition) fade 0.25 clip waveStart;   (From may be "any"; fade and clip optional)
    bool transitionStatement(size_t statementLine, size_t statementStart) {
        if (blockDepth_) return fail("Transitions must be declared at top level.", statementLine);
        spaces();
        const std::string from = identifier();
        spaces();
        if (from.empty() || source_.compare(position_, 2, "->") != 0)
            return fail("Expected 'transition From -> To when (condition);'.", statementLine);
        position_ += 2;
        spaces();
        const std::string to = identifier();
        if (to.empty()) return fail("Expected a state name after '->'.", statementLine);
        if (from != "any" && stateIndex(from) < 0) return fail("Unknown state '" + from + "' (declare it before the transition).", statementLine);
        if (stateIndex(to) < 0) return fail("Unknown state '" + to + "' (declare it before the transition).", statementLine);
        if (from == to) return fail("A transition must go to another state.", statementLine);
        spaces();
        if (!keywordAtPosition("when")) return fail("Expected 'when (condition)' after the target state.", statementLine);
        position_ += 4;
        AsterTransition transition{from, to, {}, 0.25f, statementLine};
        program_.transitionCode.emplace_back();
        code_ = &program_.transitionCode.back();
        const bool ok = condition("when", statementLine, transition.condition, transition.conditionSpan);
        code_ = &program_.code[0];
        if (!ok) return false;
        spaces();
        if (keywordAtPosition("fade")) {
            position_ += 4;
            spaces();
            const size_t numberStart = position_;
            const char* begin = source_.data() + position_;
            const auto parsed = std::from_chars(begin, source_.data() + source_.size(), transition.fade);
            if (parsed.ec != std::errc{} || !std::isfinite(transition.fade) || transition.fade < 0.0f)
                return fail("Expected a fade time in seconds (0 or more) after 'fade'.", statementLine);
            position_ += parsed.ptr - begin;
            transition.fadeSpan = {numberStart, position_};
            spaces();
        }
        if (keywordAtPosition("clip")) {
            position_ += 4;
            spaces();
            const size_t clipStart = position_;
            transition.clip = identifier();
            if (transition.clip.empty()) return fail("Expected a clip field after 'clip'.", statementLine);
            if (!isClipField(transition.clip))
                return fail("'" + transition.clip + "' is not a clip field: declare 'expose clip " + transition.clip +
                            ";' before the transition.", statementLine);
            for (const auto& s : program_.states)
                if (s.clip == transition.clip)
                    return fail("Clip '" + transition.clip + "' plays in state '" + s.name +
                                "'; a transition clip must be a clip of its own.", statementLine);
            transition.clipSpan = {clipStart, position_};
            spaces();
        }
        if (!take(';')) return fail("Expected ';' after transition.", statementLine);
        transition.statementSpan = {statementStart, position_};
        program_.transitions.push_back(std::move(transition));
        return true;
    }

    bool ifStatement(size_t statementLine) {
        std::string conditionText;
        AsterSpan conditionSpan;
        if (!condition("if", statementLine, conditionText, conditionSpan)) return false;
        spaces();
        if (!take('{')) return fail("Expected '{' after if condition.", statementLine);
        const size_t falseJump = emit(Op::JumpIfFalse);
        conditions_.push_back(conditionText);
        conditionSpans_.push_back(conditionSpan);
        if (!parseBlock(statementLine)) return false;
        conditions_.pop_back();
        conditionSpans_.pop_back();
        (*code_)[falseJump].target = code_->size();

        skipWhitespaceAndComments();
        if (failed_) return false;
        if (!keywordAtPosition("else")) return true;
        position_ += 4;
        skipWhitespaceAndComments();
        if (failed_) return false;
        const size_t endJump = emit(Op::Jump);
        (*code_)[falseJump].target = code_->size();
        conditions_.push_back("not (" + conditionText + ")");
        conditionSpans_.push_back(conditionSpan);
        if (keywordAtPosition("if")) {
            position_ += 2;
            spaces();
            if (!ifStatement(statementLine)) return false;
        } else {
            if (!take('{')) return fail("Expected 'if' or '{' after else.", statementLine);
            if (!parseBlock(statementLine)) return false;
        }
        conditions_.pop_back();
        conditionSpans_.pop_back();
        (*code_)[endJump].target = code_->size();
        return true;
    }

    // while (condition) { ... }
    bool whileStatement(size_t statementLine) {
        spaces();
        const size_t loopStart = code_->size();
        std::string text;
        AsterSpan span;
        if (!condition("while", statementLine, text, span)) return false;
        spaces();
        if (!take('{')) return fail("Expected '{' after while condition.", statementLine);
        const size_t exitJump = emit(Op::JumpIfFalse);
        loops_.emplace_back();
        loops_.back().handlerDepth = handlerDepth_;
        if (!parseBlock(statementLine)) return false;
        for (size_t jump : loops_.back().continues) (*code_)[jump].target = loopStart;
        const size_t backJump = emit(Op::Jump);
        (*code_)[backJump].target = loopStart;
        (*code_)[exitJump].target = code_->size();
        for (size_t jump : loops_.back().breaks) (*code_)[jump].target = code_->size();
        loops_.pop_back();
        return true;
    }

    // for (init; condition; step) { ... }   init and step are statements, the condition optional
    bool forStatement(size_t statementLine) {
        spaces();
        if (!take('(')) return fail("Expected '(' after for.", statementLine);
        // for (float value in group) - iterate a group
        {
            const size_t headerStart = position_;
            AsterValueType loopType = AsterValueType::Float;
            std::string first = identifier();
            const bool constant = first == "const";
            if (constant) {
                spaces();
                first = identifier();
            }
            if (typeWord(first, loopType)) {
                spaces();
                const std::string loopName = identifier();
                spaces();
                if (!loopName.empty() && keywordAtPosition("in")) {
                    position_ += 2;
                    return forEachStatement(statementLine, loopName, constant);
                }
            }
            position_ = headerStart;
        }
        localScopes_.emplace_back(); // the init's locals belong to the for
        if (!take(';')) {
            if (!statement()) return false; // the init statement takes its own ';'
        }
        spaces();
        const size_t loopStart = code_->size();
        const bool hasCondition = !take(';');
        size_t exitJump = 0;
        if (hasCondition) {
            if (!expression()) return false;
            spaces();
            if (!take(';')) return fail("Expected ';' after the for condition.", statementLine);
            exitJump = emit(Op::JumpIfFalse);
        }
        // The step runs after the body but is written before it: compile it into its own buffer
        std::vector<Instruction> stepCode;
        {
            std::vector<Instruction>* saved = code_;
            code_ = &stepCode;
            const bool ok = forStepClause(statementLine);
            code_ = saved;
            if (!ok) return false;
        }
        spaces();
        if (!take('{')) return fail("Expected '{' after for.", statementLine);
        loops_.emplace_back();
        loops_.back().handlerDepth = handlerDepth_;
        if (!parseBlock(statementLine)) return false;
        const size_t continueTarget = code_->size();
        for (size_t jump : loops_.back().continues) (*code_)[jump].target = continueTarget;
        for (Instruction& step : stepCode) // its jumps (&&, ||) counted from its own start
            if (step.op == Op::Jump || step.op == Op::JumpIfFalse || step.op == Op::JumpIfTrue || step.op == Op::TryBegin)
                step.target += continueTarget;
        code_->insert(code_->end(), stepCode.begin(), stepCode.end());
        const size_t backJump = emit(Op::Jump);
        (*code_)[backJump].target = loopStart;
        if (hasCondition) (*code_)[exitJump].target = code_->size();
        for (size_t jump : loops_.back().breaks) (*code_)[jump].target = code_->size();
        loops_.pop_back();
        localScopes_.pop_back(); // the for's init scope
        return true;
    }

    // for (float value in group) { ... }   the group is evaluated once
    bool forEachStatement(size_t statementLine, const std::string& name, bool constant) {
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(')')) return fail("Expected ')' after the group.", statementLine);
        spaces();
        if (!take('{')) return fail("Expected '{' after for.", statementLine);
        localScopes_.emplace_back(); // the loop's hidden slots and the loop variable
        const int groupSlot = localSlots_++;
        const int indexSlot = localSlots_++;
        const int valueSlot = localSlots_++;
        localScopes_.back().push_back({"$group", groupSlot, AsterValueType::Float});
        localScopes_.back().push_back({"$index", indexSlot, AsterValueType::Float});
        localScopes_.back().push_back({name, valueSlot, AsterValueType::Float, constant});
        code_->push_back({Op::DeclareLocal, statementLine, {}, static_cast<float>(groupSlot)});
        code_->push_back({Op::Literal, statementLine, {}, 0.0f});
        code_->push_back({Op::DeclareLocal, statementLine, {}, static_cast<float>(indexSlot)});
        const size_t loopStart = code_->size();
        code_->push_back({Op::LoadSlot, statementLine, {}, static_cast<float>(indexSlot)});
        code_->push_back({Op::LoadSlot, statementLine, {}, static_cast<float>(groupSlot)});
        code_->push_back({Op::GroupLength, statementLine});
        emit(Op::Less);
        const size_t exitJump = emit(Op::JumpIfFalse);
        code_->push_back({Op::LoadSlot, statementLine, {}, static_cast<float>(groupSlot)});
        code_->push_back({Op::LoadSlot, statementLine, {}, static_cast<float>(indexSlot)});
        code_->push_back({Op::GroupGet, statementLine});
        code_->push_back({Op::DeclareLocal, statementLine, {}, static_cast<float>(valueSlot)});
        loops_.emplace_back();
        loops_.back().handlerDepth = handlerDepth_;
        if (!parseBlock(statementLine)) return false;
        for (const size_t jump : loops_.back().continues) (*code_)[jump].target = code_->size();
        code_->push_back({Op::LoadSlot, statementLine, {}, static_cast<float>(indexSlot)});
        code_->push_back({Op::Literal, statementLine, {}, 1.0f});
        emit(Op::Add);
        code_->push_back({Op::StoreSlot, statementLine, {}, static_cast<float>(indexSlot)});
        const size_t backJump = emit(Op::Jump);
        (*code_)[backJump].target = loopStart;
        (*code_)[exitJump].target = code_->size();
        for (const size_t jump : loops_.back().breaks) (*code_)[jump].target = code_->size();
        loops_.pop_back();
        localScopes_.pop_back();
        return true;
    }

    // The step of a for header: any statement, with the closing ')' standing in for the ';' it
    // expects (so `i = 0`, `i += 2` and `i++` all work). Consumes the ')' either way.
    bool forStepClause(size_t statementLine) {
        spaces();
        if (position_ < source_.size() && source_[position_] == ')') {
            ++position_; // no step
            return true;
        }
        size_t close = position_;
        int depth = 0;
        for (; close < source_.size(); ++close) {
            if (source_[close] == '(') ++depth;
            else if (source_[close] == ')') {
                if (depth == 0) break;
                --depth;
            }
        }
        if (close == source_.size()) return fail("Expected ')' after the for step.", statementLine);
        source_[close] = ';';
        const bool ok = statement();
        source_[close] = ')';
        return ok;
    }

    // break; / continue;
    bool loopJumpStatement(size_t statementLine, bool continuing) {
        if (loops_.empty())
            return fail(std::string(continuing ? "continue" : "break") + " is only allowed inside a loop.",
                        statementLine);
        spaces();
        if (!take(';')) return fail("Expected ';'.", statementLine);
        // Leave every try between the loop and here, so its handler does not stay armed.
        for (int depth = loops_.back().handlerDepth; depth < handlerDepth_; ++depth) emit(Op::TryEnd);
        const size_t jump = emit(Op::Jump);
        (continuing ? loops_.back().continues : loops_.back().breaks).push_back(jump);
        return true;
    }

    bool parseBlock(size_t statementLine) {
        ++blockDepth_;
        localScopes_.emplace_back(); // locals declared here go out of scope at its end
        instanceScopes_.emplace_back();
        while (position_ < source_.size()) {
            skipWhitespaceAndComments();
            if (failed_) return false;
            if (take('}')) {
                --blockDepth_;
                localScopes_.pop_back();
                instanceScopes_.pop_back();
                return true;
            }
            if (!statement()) return false;
        }
        return fail("Unterminated block.", statementLine);
    }

    bool keywordAtPosition(const char* keyword) const {
        const size_t length = std::char_traits<char>::length(keyword);
        return source_.compare(position_, length, keyword) == 0 &&
               (position_ + length == source_.size() ||
                !((source_[position_ + length] >= 'a' && source_[position_ + length] <= 'z') ||
                  (source_[position_ + length] >= 'A' && source_[position_ + length] <= 'Z') ||
                  source_[position_ + length] == '_'));
    }

    size_t emit(Op op) {
        code_->push_back({op, line_, {}});
        return code_->size() - 1;
    }

    bool isClass(const std::string& name) const {
        const auto member = program_.members.find(name);
        return member != program_.members.end() && member->second.kind == AsterProgram::Member::Kind::Class;
    }

    // Class.member must exist, so a misspelt one is found before the line ever runs. (Inside the class
    // itself it may still be declared further down.)
    bool classHas(const std::string& name, size_t line) {
        const size_t dot = name.find_last_of('.');
        if (dot == std::string::npos) return true;
        const std::string type = name.substr(0, dot);
        if (!isClass(type) || program_.members.contains(name) ||
            std::find(classStack_.begin(), classStack_.end(), type) != classStack_.end()) return true;
        return fail("'" + type + "' has no '" + name.substr(dot + 1) + "'.", line);
    }

    bool qualifiedTail(std::string& name) {
        while (take('.')) {
            const auto part = identifier();
            if (part.empty()) return fail("Expected a member name after '.'.");
            if (!name.empty()) name += '.';
            name += part;
        }
        return true;
    }

    bool emitImport(Op op, const AsterProgram::Import& imported, const std::string& name, size_t dot, size_t line) {
        std::string member = imported.member;
        if (dot != std::string::npos) {
            if (!member.empty()) member += '.';
            member += name.substr(dot + 1);
        }
        if (member.empty()) return fail("Expected a member name after '" + name + "'.", line);
        Instruction instruction{op, line, std::move(member)};
        instruction.objectField = imported.script;
        instruction.importTarget = imported.target;
        code_->push_back(std::move(instruction));
        return true;
    }

    // The arguments after a call's '(': expressions, with int parameters truncated.
    bool argumentList(const AsterProgram::Member* method, size_t& count) {
        count = 0;
        spaces();
        if (!take(')')) {
            for (;;) {
                if (!expression()) return false;
                if (method && count < method->paramTypes.size()) {
                    // An int parameter truncates, a bool one becomes 1 or 0, a struct one copies (like C++)
                    if (method->paramTypes[count] == AsterValueType::Int ||
                        method->paramTypes[count] == AsterValueType::Bool) convertTo(method->paramTypes[count]);
                    else if (count < method->paramClasses.size() && isStructName(method->paramClasses[count]))
                        code_->push_back({Op::CopyValue, line_});
                }
                ++count;
                spaces();
                if (take(',')) { spaces(); continue; }
                if (take(')')) break;
                return fail("Expected ',' or ')' after an argument.");
            }
        }
        return true;
    }

    // Module.function(args), with '(' already consumed: declared by the host's module rules.
    bool hostCall(const std::string& module, const std::string& function) {
        const AsterFunctionRule* rule = nullptr;
        for (const AsterFunctionRule& candidate : rules_.functions)
            if (candidate.module == module && candidate.name == function) {
                rule = &candidate;
                break;
            }
        if (!rule) return fail("Unknown " + module + " function '" + function + "'.");
        size_t arguments = 0;
        if (!argumentList(nullptr, arguments) ||
            !argumentCount(module + "." + function, {rule->minArgs, rule->maxArgs}, arguments)) return false;
        code_->push_back({Op::HostCall, line_, module + "." + function, static_cast<float>(arguments)});
        return true;
    }

    bool argumentCount(const std::string& what, std::pair<int, int> range, size_t given) {
        const int count = static_cast<int>(given);
        if (count >= range.first && count <= range.second) return true;
        return fail(what + " takes " + (range.first == range.second ? std::to_string(range.first) :
                    std::to_string(range.first) + " to " + std::to_string(range.second)) + " value(s).");
    }

    // The classes a module's host offers, under the name the script gave the module: Ui.Text, and the
    // objects it always has (Ui.objective).
    void declareHostClasses(const std::string& module, const std::string& alias) {
        for (const AsterFunctionRule& rule : rules_.functions) {
            const size_t dot = rule.name.find('.');
            if (rule.module != module || dot == std::string::npos) continue;
            const std::string name = alias + "." + rule.name.substr(0, dot), member = rule.name.substr(dot + 1);
            if (!isClass(name)) {
                program_.members.try_emplace(name, AsterProgram::Member{AsterProgram::Member::Kind::Class, false});
                program_.classes.push_back({name});
                program_.classes.back().host = module + "." + rule.name.substr(0, dot);
            }
            AsterProgram::Class& type = *findClass(name);
            if (rule.minArgs == AsterFunctionRule::kObject) {
                type.shared = alias + "." + member;
                instanceMembers_[type.shared] = name;
                hostObjects_.insert(type.shared);
            } else if (rule.minArgs == AsterFunctionRule::kField || rule.minArgs == AsterFunctionRule::kReadOnly) {
                type.fields.push_back(member);
                if (rule.minArgs == AsterFunctionRule::kReadOnly) type.readOnly.push_back(member);
            } else {
                if (member != "new") type.methods.push_back(member);
                type.args[member] = {rule.minArgs, rule.maxArgs};
            }
        }
    }

    const AsterProgram::Class* hostClass(const std::string& name) {
        const AsterProgram::Class* type = name.empty() ? nullptr : findClass(name);
        return type && !type->host.empty() ? type : nullptr;
    }

    // "hint.size", "Ui.objective.size": a variable holding an instance, and what is asked of it
    bool splitReceiver(const std::string& name, std::string& receiver, std::string& member) const {
        const size_t dot = name.find_last_of('.');
        if (dot == std::string::npos) return false;
        receiver = name.substr(0, dot);
        member = name.substr(dot + 1);
        return !instanceClass(receiver).empty();
    }

    bool failOnClass(const std::string& type, size_t line) {
        return fail("'" + type + "' is a kind of object, not one of them: make one first, " + type + " name = new " + type + "(...);", line);
    }

    std::string listed(const std::vector<std::string>& names) const {
        std::string text;
        for (const std::string& name : names) text += (text.empty() ? "" : ", ") + name;
        return text;
    }

    bool call(const std::string& name) {
        if (std::string receiver, method; splitReceiver(name, receiver, method))
            if (const AsterProgram::Class* type = hostClass(instanceClass(receiver))) {
                const auto wanted = type->args.find(method);
                if (wanted == type->args.end() || method == "new")
                    return fail("'" + type->name + "' has no '" + method + "' to call (" + listed(type->methods) + ").");
                const std::pair<int, int> range = wanted->second;
                emitReceiverLoad(receiver, line_);
                size_t arguments = 0;
                if (!argumentList(nullptr, arguments) || !argumentCount(name, range, arguments)) return false;
                code_->push_back({Op::CallHostMethod, line_, method, static_cast<float>(arguments)});
                return true;
            }
        if (const size_t last = name.find_last_of('.'); last != std::string::npos && hostClass(name.substr(0, last)))
            return failOnClass(name.substr(0, last), line_);
        // instance.method(...) - a receiver, not a plain function
        const size_t dot = name.find('.');
        // Module.function(...) - a host function, also as a statement of its own
        if (dot != std::string::npos) {
            const auto module = moduleAliases_.find(name.substr(0, dot));
            if (module != moduleAliases_.end()) return hostCall(module->second, name.substr(dot + 1));
        }
        if (dot != std::string::npos && name.substr(0, dot) == "super") {
            if (classStack_.empty()) return fail("super is only available in a method.", line_);
            const std::string parent = parentOf(classStack_.back());
            if (parent.empty()) return fail("The class has no parent class.", line_);
            const std::string property = name.substr(dot + 1);
            if (!hasMethod(parent, property))
                return fail("Unknown parent method '" + parent + "." + property + "'.", line_);
            code_->push_back({Op::LoadSlot, line_, {}, 0.0f}); // this
            const auto method = program_.members.find(parent + "." + property);
            size_t arguments = 0;
            if (!argumentList(method != program_.members.end() ? &method->second : nullptr, arguments))
                return false;
            if (method != program_.members.end() && arguments != method->second.params.size())
                return fail("'" + parent + "." + property + "' takes " +
                            std::to_string(method->second.params.size()) + " argument(s).", line_);
            Instruction instruction{Op::CallMethod, line_, property,
                static_cast<float>(method != program_.members.end() ? method->second.params.size() : arguments)};
            instruction.objectField = parent + "." + property;
            code_->push_back(std::move(instruction));
            return true;
        }
        if (dot != std::string::npos) {
            AsterValueType receiverType = AsterValueType::Float;
            if (declaredType(name.substr(0, dot), receiverType) && receiverType == AsterValueType::Group) {
                const std::string property = name.substr(dot + 1);
                const int kind = property == "add" ? 0 : property == "remove" ? 1 : property == "insert" ? 2 :
                                 property == "contains" ? 3 : -1;
                if (kind < 0) return fail("Unknown group method '" + property + "' (add, remove, insert, contains).");
                if (kind < 3 && isConstant(name.substr(0, dot))) return failConstant(name.substr(0, dot), line_);
                emitReceiverLoad(name.substr(0, dot), line_);
                size_t arguments = 0;
                if (!argumentList(nullptr, arguments)) return false;
                const size_t wanted = kind == 2 ? 2 : 1;
                if (arguments != wanted)
                    return fail("group." + property + " takes " + std::to_string(wanted) + " value(s).", line_);
                code_->push_back({kind == 0 ? Op::GroupAdd : kind == 1 ? Op::GroupRemove :
                                  kind == 2 ? Op::GroupInsert : Op::GroupContains, line_});
                return true;
            }
            const std::string type = instanceClass(name.substr(0, dot));
            if (!type.empty()) {
                const std::string property = name.substr(dot + 1);
                const auto method = program_.members.find(type + "." + property);
                if (method == program_.members.end() ||
                    method->second.kind != AsterProgram::Member::Kind::Function)
                    return fail("Unknown method '" + type + "." + property + "'.");
                emitReceiverLoad(name.substr(0, dot), line_);
                size_t arguments = 0;
                if (!argumentList(&method->second, arguments)) return false;
                if (arguments != method->second.params.size())
                    return fail("'" + type + "." + property + "' takes " +
                                std::to_string(method->second.params.size()) + " argument(s).");
                code_->push_back({Op::CallMethod, line_, property, static_cast<float>(method->second.params.size())});
                return true;
            }
        }
        if (!classHas(name, line_)) return false;
        const auto callee = program_.members.find(name);
        const bool known = callee != program_.members.end() &&
                           callee->second.kind == AsterProgram::Member::Kind::Function;
        size_t arguments = 0;
        if (!argumentList(known ? &callee->second : nullptr, arguments)) return false;
        const auto imported = program_.imports.find(name.substr(0, dot));
        if (imported != program_.imports.end()) {
            if (arguments)
                return fail("Imported functions take no arguments (share values through public members). If '" +
                            imported->first + "' is a package, it is not installed.");
            return emitImport(Op::CallScript, imported->second, name, dot, line_);
        }
        if (known && callee->second.params.size() != arguments)
            return fail("'" + name + "' takes " + std::to_string(callee->second.params.size()) + " argument(s).");
        if (known && callee->second.abstract)
            return fail("'" + name + "' is an interface method: call it on an instance.");
        // Class.method(...): there is no instance, so its `this` is empty
        const bool onClass = known && dot != std::string::npos && isClass(name.substr(0, name.find_last_of('.')));
        code_->push_back({Op::CallLocal, line_, name, onClass ? 1.0f : 0.0f});
        return true;
    }

    bool atom() {
        spaces();
        if (take('"')) { // a string value
            --position_;
            std::string text;
            if (!quotedText(line_, text)) return false;
            code_->push_back({Op::LiteralString, line_, std::move(text)});
            return true;
        }
        if (take('(')) {
            if (!expression()) return false;
            spaces();
            return take(')') || fail("Expected ')' in expression.");
        }
        if (take('-')) {
            if (!atom()) return false;
            emit(Op::Negate);
            return true;
        }
        if (take('!')) { // binds tighter than a comparison, like C
            if (!atom()) return false;
            emit(Op::Not);
            return true;
        }
        const size_t start = position_;
        if (position_ < source_.size() &&
            (std::isalpha(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_')) {
            while (position_ < source_.size() &&
                   (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                ++position_;
            auto name = source_.substr(start, position_ - start);
            // A namespace-qualified name: extend while the prefix names a class or member
            size_t scan = position_;
            while (scan < source_.size() && source_[scan] == '.') {
                size_t next = scan + 1;
                while (next < source_.size() &&
                       (std::isalnum(static_cast<unsigned char>(source_[next])) || source_[next] == '_'))
                    ++next;
                if (next == scan + 1) break;
                const std::string candidate = name + source_.substr(scan, next - scan);
                if (!isClass(candidate) && !program_.members.contains(candidate) && !enumValues_.contains(candidate) &&
                    !hostObjects_.contains(candidate))
                    break;
                name = candidate;
                scan = next;
            }
            position_ = scan;
            if (name == "super") { // super.method(...) calls the parent's implementation
                if (classStack_.empty()) return fail("super is only available in a method.");
                spaces();
                if (position_ >= source_.size() || source_[position_] != '.')
                    return fail("Use super.method(...) to call the parent's method.");
                ++position_;
                const size_t memberStart = position_;
                while (position_ < source_.size() &&
                       (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                    ++position_;
                const std::string method = source_.substr(memberStart, position_ - memberStart);
                spaces();
                if (!take('(')) return fail("super is only for method calls: super.method(...).");
                return call("super." + method);
            }
            if (const auto constant = enumValues_.find(name); constant != enumValues_.end()) {
                code_->push_back({Op::Literal, line_, {}, constant->second});
                return true;
            }
            // A vector's components and length: v.x, v.y, v.z, v.length
            AsterValueType nameType = AsterValueType::Float;
            if (declaredType(name, nameType) && nameType == AsterValueType::Vec &&
                position_ < source_.size() && source_[position_] == '.') {
                ++position_;
                const size_t memberStart = position_;
                while (position_ < source_.size() &&
                       (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                    ++position_;
                const std::string property = source_.substr(memberStart, position_ - memberStart);
                const int component = property == "x" ? 0 : property == "y" ? 1 : property == "z" ? 2 : -1;
                if (component < 0 && property != "length")
                    return fail("Unknown vector property '" + property + "' (x, y, z, length).");
                emitReceiverLoad(name, line_);
                if (component >= 0)
                    code_->push_back({Op::GetVec, line_, property, static_cast<float>(component)});
                else
                    code_->push_back({Op::VecLength, line_});
                return true;
            }
            // A group's length and elements: g.length, g[0]
            if (declaredType(name, nameType) && nameType == AsterValueType::Group) {
                if (position_ < source_.size() && source_[position_] == '.') {
                    ++position_;
                    const size_t memberStart = position_;
                    while (position_ < source_.size() &&
                           (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                        ++position_;
                    const std::string property = source_.substr(memberStart, position_ - memberStart);
                    if (position_ < source_.size() && source_[position_] == '(') {
                        ++position_;
                        return call(name + "." + property);
                    }
                    if (property != "length")
                        return fail("Unknown group property '" + property + "' (length).");
                    emitReceiverLoad(name, line_);
                    code_->push_back({Op::GroupLength, line_});
                    return true;
                }
                if (position_ < source_.size() && source_[position_] == '[') {
                    emitReceiverLoad(name, line_);
                    ++position_;
                    spaces();
                    if (!expression()) return false;
                    spaces();
                    if (!take(']')) return fail("Expected ']' after the index.");
                    code_->push_back({Op::GroupGet, line_});
                    return true;
                }
            }
            // A string's length and characters: s.length, s[0]
            if (declaredType(name, nameType) && nameType == AsterValueType::String &&
                (!isExposedField(name) || isStringField(name))) {
                if (position_ < source_.size() && source_[position_] == '.') {
                    ++position_;
                    const size_t memberStart = position_;
                    while (position_ < source_.size() &&
                           (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                        ++position_;
                    const std::string property = source_.substr(memberStart, position_ - memberStart);
                    if (property != "length")
                        return fail("Unknown string property '" + property + "' (length).");
                    emitReceiverLoad(name, line_);
                    code_->push_back({Op::StringLength, line_});
                    return true;
                }
                if (position_ < source_.size() && source_[position_] == '[') {
                    emitReceiverLoad(name, line_);
                    ++position_;
                    spaces();
                    if (!expression()) return false;
                    spaces();
                    if (!take(']')) return fail("Expected ']' after the index.");
                    code_->push_back({Op::StringIndex, line_});
                    return true;
                }
            }
            if (const int slot = slotIndex(name); slot >= 0 &&
                // an instance-typed slot still owns its `.field` / `.method`
                !(position_ < source_.size() && source_[position_] == '.' && !instanceClass(name).empty())) {
                code_->push_back({Op::LoadSlot, line_, {}, static_cast<float>(slot)});
                return true;
            }
            // Inside a method, its class's fields and methods come before anything global
            if (!classStack_.empty()) {
                const std::string& type = classStack_.back();
                const bool callNext = position_ < source_.size() && source_[position_] == '(';
                if (callNext && hasMethod(type, name)) {
                    ++position_; // '('
                    return call("this." + name);
                }
                if (!callNext && hasField(type, name)) {
                    code_->push_back({Op::LoadSlot, line_, {}, 0.0f}); // this
                    code_->push_back({Op::GetField, line_, name});
                    return true;
                }
            }
            if (const std::string type = instanceClass(name); !type.empty()) {
                if (position_ >= source_.size() || source_[position_] != '.') {
                    emitReceiverLoad(name, line_); // the value itself: pass, alias or return it
                    return true;
                }
                ++position_;
                const size_t memberStart = position_;
                while (position_ < source_.size() &&
                       (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                    ++position_;
                const std::string property = source_.substr(memberStart, position_ - memberStart);
                if (property.empty()) return fail("Expected a field or method after '" + name + ".'.");
                if (position_ < source_.size() && source_[position_] == '(') {
                    ++position_;
                    return call(name + "." + property);
                }
                if (!hasField(type, property)) return failField(type, property, line_);
                emitReceiverLoad(name, line_);
                code_->push_back({Op::GetField, line_, property});
                return true;
            }
            const auto imported = program_.imports.find(name);
            if (imported != program_.imports.end() || isClass(name)) {
                if (!qualifiedTail(name)) return false;
                spaces();
                if (take('(')) return call(name);
                if (imported != program_.imports.end())
                    return emitImport(Op::ReadScript, imported->second, name, name.find('.'), line_);
                if (name.find('.') == std::string::npos) return fail("Expected a qualified member name after '" + name + "'.");
                if (!classHas(name, line_)) return false;
                code_->push_back({Op::Load, line_, name});
                return true;
            }
            if (name == "Math" && position_ < source_.size() && source_[position_] == '.') {
                ++position_;
                const size_t member = position_;
                while (position_ < source_.size() &&
                       (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                    ++position_;
                const std::string function = source_.substr(member, position_ - member);
                if (function == "pi" && !(position_ < source_.size() && source_[position_] == '(')) {
                    code_->push_back({Op::Literal, line_, {}, 3.14159265f});
                    return true;
                }
                const MathEntry* entry = mathFunction(function);
                if (!entry)
                    return fail("Unknown Math function '" + function +
                                "' (abs, min, max, clamp, lerp, floor, ceil, round, sqrt, sin, cos, tan, atan2, pow, mod, sign, random; pi).");
                spaces();
                if (!take('(')) return fail("Expected '(' after Math." + function + ".");
                for (int argument = 0; argument < entry->arity; ++argument) {
                    if (argument) {
                        spaces();
                        if (!take(',')) return fail("Expected ',' between Math." + function + " arguments.");
                    }
                    spaces();
                    if (!expression()) return false;
                }
                spaces();
                if (!take(')')) return fail("Expected ')' after Math." + function + " arguments.");
                code_->push_back({Op::Math, line_, {}, static_cast<float>(static_cast<int>(entry->fn))});
                return true;
            }
            if (position_ < source_.size() && source_[position_] == '.') { // Module.property or clip.property
                ++position_;
                const size_t member = position_;
                while (position_ < source_.size() &&
                       (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                    ++position_;
                const std::string property = source_.substr(member, position_ - member);
                if (property.empty()) return fail("Expected a property name after '" + name + ".'.");
                if (isClipField(name)) {
                    std::string clipError;
                    if (rules_.clipProperty && !rules_.clipProperty(name, property, false, clipError))
                        return fail(clipError);
                    Instruction instruction{Op::GetClipProperty, line_, property};
                    instruction.objectField = name;
                    code_->push_back(std::move(instruction));
                    return true;
                }
                const auto alias = moduleAliases_.find(name);
                if (alias == moduleAliases_.end())
                    return fail("Unknown name '" + name + "'. Include its module or declare 'expose clip " + name + ";'.");
                // Module.function(args): a host function the module rules declare.
                if (position_ < source_.size() && source_[position_] == '(') {
                    ++position_;
                    return hostCall(alias->second, property);
                }
                std::string fullProperty = property;
                if (std::find(rules_.pathModules.begin(), rules_.pathModules.end(), alias->second) !=
                    rules_.pathModules.end()) {
                    // Widget events: Ui.<widgetId>.<event>. A widget id may itself contain dots
                    // ("hud.track.clicked"), so the remaining segments join the property and the
                    // last one names the event.
                    while (position_ < source_.size() && source_[position_] == '.') {
                        ++position_;
                        const size_t part = position_;
                        while (position_ < source_.size() &&
                               (std::isalnum(static_cast<unsigned char>(source_[position_])) ||
                                source_[position_] == '_')) ++position_;
                        if (position_ == part)
                            return fail("Expected a widget event after '" + fullProperty + ".'.");
                        fullProperty += '.';
                        fullProperty.append(source_, part, position_ - part);
                    }
                }
                std::string hostError;
                if (rules_.property && !rules_.property(alias->second, fullProperty, false, hostError))
                    return fail(hostError);
                code_->push_back({Op::GetProperty, line_, alias->second + "." + fullProperty});
                return true;
            }
            spaces();
            if (name == "vec" && position_ < source_.size() && source_[position_] == '(') {
                ++position_;
                for (int component = 0; component < 3; ++component) {
                    if (component) {
                        spaces();
                        if (!take(',')) return fail("Expected ',' between vec components.");
                    }
                    spaces();
                    if (!expression()) return false;
                }
                spaces();
                if (!take(')')) return fail("Expected ')' after vec components.");
                code_->push_back({Op::MakeVec, line_});
                return true;
            }
            if (name == "group" && position_ < source_.size() && source_[position_] == '(') {
                ++position_;
                code_->push_back({Op::MakeGroup, line_});
                spaces();
                if (!take(')')) {
                    for (;;) {
                        spaces();
                        if (!expression()) return false;
                        code_->push_back({Op::GroupAdd, line_});
                        spaces();
                        if (take(',')) continue;
                        if (take(')')) break;
                        return fail("Expected ',' or ')' after a group value.");
                    }
                }
                return true;
            }
            if (name == "timerFinished") {
                if (!take('(')) return fail("Expected '(' after timerFinished.");
                spaces();
                if (!take('"')) return fail("Expected a quoted timer name.");
                std::string timer;
                while (position_ < source_.size() && source_[position_] != '"') {
                    const char c = source_[position_++];
                    if (c == '\n') return fail("Timer names cannot span lines.");
                    timer.push_back(c);
                }
                if (!take('"')) return fail("Unterminated timer name.");
                spaces();
                if (!take(')')) return fail("Expected ')' after the timer name.");
                code_->push_back({Op::TimerFinished, line_, std::move(timer)});
                return true;
            }
            if (take('(')) return call(name);
            // An exposed object field is a value: its persistent scene id as text
            for (const AsterExposedField& field : program_.fields)
                if (field.name == name && field.type == AsterFieldType::Object) {
                    code_->push_back({Op::LoadObject, line_, name});
                    return true;
                }
            if (name == "true" || name == "false")
                code_->push_back({Op::Literal, line_, {}, name == "true" ? 1.f : 0.f});
            else if (name == "deltaTime") emit(Op::DeltaTime);
            else if (phase_ == AsterScriptPhase::Marker && !program_.members.contains(name) &&
                     std::find(markerParams_.begin(), markerParams_.end(), name) != markerParams_.end())
                emit(name == "extra" ? Op::EventExtra : Op::EventValue);
            else code_->push_back({Op::Load, line_, std::move(name)});
            return true;
        }
        float value = 0;
        const char* begin = source_.data() + start;
        const auto parsed = std::from_chars(begin, source_.data() + source_.size(), value);
        if (parsed.ec != std::errc{} || !std::isfinite(value)) return fail("Expected a finite number or variable.");
        position_ += parsed.ptr - begin;
        code_->push_back({Op::Literal, line_, {}, value});
        return true;
    }

    bool product() {
        if (!atom()) return false;
        for (;;) {
            spaces();
            const bool multiply = take('*');
            if (!multiply && !take('/')) return true;
            if (!atom()) return false;
            emit(multiply ? Op::Multiply : Op::Divide);
        }
    }

    // Everything looser than arithmetic, from tighter to looser: a comparison, &&, ||. All leave 1 or 0.
    bool expression() { return logical(false); }

    // `a && b && ...` (conjunction) or `a || b || ...` over the level below it, short circuit
    bool logical(bool conjunction) {
        const auto operand = [&] { return conjunction ? comparison() : logical(true); };
        const char* const symbol = conjunction ? "&&" : "||";
        if (!operand()) return false;
        for (;;) {
            spaces();
            if (source_.compare(position_, 2, symbol) != 0) return true;
            position_ += 2;
            // The jump pops the left value; the false && / true || path pushes its own
            const size_t shortJump = emit(conjunction ? Op::JumpIfFalse : Op::JumpIfTrue);
            if (!operand()) return false;
            emit(Op::Truth);
            const size_t endJump = emit(Op::Jump);
            (*code_)[shortJump].target = code_->size();
            code_->push_back({Op::Literal, line_, {}, conjunction ? 0.0f : 1.0f});
            (*code_)[endJump].target = code_->size();
        }
    }

    // `a op b`, or just `a`
    bool comparison() {
        if (!sum()) return false;
        Op op = Op::Equal;
        if (!comparisonOperator(op)) return true;
        if (!sum()) return false;
        emit(op);
        if (comparisonOperator(op)) return fail("Join comparisons with && or ||: a < b && b < c.");
        return true;
    }

    bool comparisonOperator(Op& op) {
        constexpr std::pair<const char*, Op> operators[] = {
            {"==", Op::Equal}, {"!=", Op::Unequal}, {">=", Op::GreaterEqual}, {"<=", Op::LessEqual},
            {">", Op::Greater}, {"<", Op::Less}};
        spaces();
        for (const auto& [text, code] : operators) {
            const size_t length = std::char_traits<char>::length(text);
            if (source_.compare(position_, length, text) != 0) continue;
            position_ += length;
            op = code;
            return true;
        }
        return false;
    }

    bool sum() {
        if (!product()) return false;
        for (;;) {
            spaces();
            const bool add = take('+');
            if (!add && !take('-')) return true;
            if (!product()) return false;
            emit(add ? Op::Add : Op::Subtract);
        }
    }

    // A dotted target with its module alias resolved ("anim.speed" -> "Animation.speed")
    std::string resolvedTarget(const std::string& name) const {
        const size_t dot = name.find('.');
        if (dot == std::string::npos) return name;
        const auto alias = moduleAliases_.find(name.substr(0, dot));
        return alias == moduleAliases_.end() ? name : alias->second + name.substr(dot);
    }

    // Reads a target of a compound assignment into the stack.
    bool emitTargetRead(const std::string& name, size_t statementLine) {
        if (const int slot = slotIndex(name); slot >= 0) {
            code_->push_back({Op::LoadSlot, statementLine, {}, static_cast<float>(slot)});
            return true;
        }
        const std::string resolved = resolvedTarget(name);
        const size_t dot = resolved.find('.');
        if (dot != std::string::npos) {
            const std::string module = resolved.substr(0, dot);
            const std::string property = resolved.substr(dot + 1);
            if (isClipField(module)) {
                std::string clipError;
                if (rules_.clipProperty && !rules_.clipProperty(module, property, false, clipError))
                    return fail(clipError, statementLine);
                Instruction instruction{Op::GetClipProperty, statementLine, property};
                instruction.objectField = module;
                code_->push_back(std::move(instruction));
                return true;
            }
            std::string hostError;
            if (rules_.property && !rules_.property(module, property, false, hostError))
                return fail(hostError, statementLine);
            code_->push_back({Op::GetProperty, statementLine, resolved});
            return true;
        }
        code_->push_back({Op::Load, statementLine, name});
        return true;
    }

    // Writes the stack's value back to a compound assignment's target.
    bool emitTargetWrite(const std::string& name, size_t statementLine) {
        AsterValueType type = AsterValueType::Float;
        if (declaredType(name, type)) convertTo(type);
        else if (memberIsBool(name)) emit(Op::Truth);
        if (const int slot = slotIndex(name); slot >= 0) {
            code_->push_back({Op::StoreSlot, statementLine, {}, static_cast<float>(slot)});
            return true;
        }
        const std::string resolved = resolvedTarget(name);
        const size_t dot = resolved.find('.');
        if (dot != std::string::npos) {
            const std::string module = resolved.substr(0, dot);
            const std::string property = resolved.substr(dot + 1);
            if (isClipField(module)) {
                std::string clipError;
                if (rules_.clipProperty && !rules_.clipProperty(module, property, true, clipError))
                    return fail(clipError, statementLine);
                Instruction instruction{Op::SetClipProperty, statementLine, property};
                instruction.objectField = module;
                code_->push_back(std::move(instruction));
                return true;
            }
            std::string hostError;
            if (rules_.property && !rules_.property(module, property, true, hostError))
                return fail(hostError, statementLine);
            code_->push_back({Op::SetProperty, statementLine, resolved});
            return true;
        }
        code_->push_back({Op::Store, statementLine, name});
        return true;
    }

    // x += e;  x -= e;  x *= e;  x /= e;  x++;  x--;   (as x = x op e)
    bool compoundAssignment(const std::string& name, char op, size_t statementLine, bool increment) {
        if (isConstant(name)) return failConstant(name, statementLine);
        std::string receiver, field;
        const bool onInstance = splitReceiver(name, receiver, field);
        if (onInstance) {
            if (!writableField(instanceClass(receiver), field, statementLine)) return false;
            emitReceiverLoad(receiver, statementLine); // for the write
            emitReceiverLoad(receiver, statementLine);
            code_->push_back({Op::GetField, statementLine, field});
        } else if (!emitTargetRead(name, statementLine)) return false;
        spaces();
        if (increment) code_->push_back({Op::Literal, statementLine, {}, 1.0f});
        else if (!expression()) return false;
        emit(op == '+' ? Op::Add : op == '-' ? Op::Subtract : op == '*' ? Op::Multiply : Op::Divide);
        spaces();
        if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
        if (!onInstance) return emitTargetWrite(name, statementLine);
        convertTo(fieldType(instanceClass(receiver), field));
        code_->push_back({Op::SetField, statementLine, field});
        return true;
    }

    bool failField(const std::string& type, const std::string& field, size_t line) {
        const AsterProgram::Class* host = hostClass(type);
        return fail(host ? "'" + type + "' has no '" + field + "' (" + listed(host->fields) + ")."
                         : "Unknown field '" + type + "." + field + "'.", line);
    }

    bool writableField(const std::string& type, const std::string& field, size_t line) {
        if (!hasField(type, field)) return failField(type, field, line);
        const AsterProgram::Class* host = hostClass(type);
        return !host || std::find(host->readOnly.begin(), host->readOnly.end(), field) == host->readOnly.end() ||
               fail("'" + type + "." + field + "' is read-only.", line);
    }

    // instance.field = expression;
    bool instanceAssignment(const std::string& instanceName, const std::string& field, size_t statementLine) {
        const std::string type = instanceClass(instanceName);
        if (!writableField(type, field, statementLine)) return false;
        emitReceiverLoad(instanceName, statementLine);
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
        if (fieldType(type, field) == AsterValueType::Bool) emit(Op::Truth);
        code_->push_back({Op::SetField, statementLine, field});
        return true;
    }

    bool directAssignment(const std::string& name, size_t statementLine, size_t statementStart) {
        statementStart_ = statementStart;
        if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name.front())) || name.front() == '_'))
            return fail("Expected an assignment target.", statementLine);
        if (isConstant(name)) return failConstant(name, statementLine);
        if (hostObjects_.contains(name))
            return fail("'" + name + "' always stays the same object: change what it has, not the object itself.", statementLine);
        if (std::string receiver, field; splitReceiver(name, receiver, field) && hostObjects_.contains(receiver))
            return instanceAssignment(receiver, field, statementLine);
        if (const size_t last = name.find_last_of('.'); last != std::string::npos && hostClass(name.substr(0, last)))
            return failOnClass(name.substr(0, last), statementLine);
        std::string resolved = name;
        const size_t separator = resolved.find('.');
        const auto prefix = resolved.substr(0, separator);
        const auto imported = program_.imports.find(prefix);
        if (imported != program_.imports.end() || isClass(prefix)) {
            if (imported == program_.imports.end() && !classHas(resolved, statementLine)) return false;
            if (!expression()) return false;
            spaces();
            if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
            if (imported != program_.imports.end())
                return emitImport(Op::WriteScript, imported->second, resolved, separator, statementLine);
            if (memberIsBool(resolved)) emit(Op::Truth);
            code_->push_back({Op::Store, statementLine, resolved});
            return true;
        }
        // A namespace-qualified member (`hud.version`): a plain variable store
        if (resolved.find('.') != std::string::npos && program_.members.contains(resolved)) {
            spaces();
            if (!expression()) return false;
            spaces();
            if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
            if (memberIsBool(resolved)) emit(Op::Truth);
            code_->push_back({Op::Store, statementLine, std::move(resolved)});
            return true;
        }
        if (separator != std::string::npos && isClipField(resolved.substr(0, separator))) {
            const std::string property = resolved.substr(separator + 1);
            std::string clipError;
            if (rules_.clipProperty && !rules_.clipProperty(resolved.substr(0, separator), property, true, clipError))
                return fail(clipError, statementLine);
            if (property == "weight" || property == "fade")
                for (const auto& s : program_.states)
                    if (s.clip == resolved.substr(0, separator))
                        return fail(resolved + " is controlled by state '" + s.name + "'; use transitions instead.", statementLine);
            spaces();
            const size_t expressionStart = position_;
            if (!expression()) return false;
            if (!inFunction_) record(resolved, expressionStart, statementLine);
            spaces();
            if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
            if (!inFunction_) program_.assignments.back().statementSpan.end = position_;
            Instruction instruction{Op::SetClipProperty, statementLine, resolved.substr(separator + 1)};
            instruction.objectField = resolved.substr(0, separator);
            code_->push_back(std::move(instruction));
            return true;
        }
        if (separator != std::string::npos) {
            const std::string base = resolved.substr(0, separator);
            const std::string type = instanceClass(base);
            if (!type.empty()) return instanceAssignment(base, resolved.substr(separator + 1), statementLine);
            AsterValueType componentType = AsterValueType::Float;
            if (declaredType(base, componentType) && componentType == AsterValueType::Vec) {
                const std::string property = resolved.substr(separator + 1);
                const int component = property == "x" ? 0 : property == "y" ? 1 : property == "z" ? 2 : -1;
                if (property == "length") return fail("length is read-only.", statementLine);
                if (component < 0)
                    return fail("Unknown vector property '" + property + "' (x, y, z).", statementLine);
                emitReceiverLoad(base, statementLine);
                spaces();
                if (!expression()) return false;
                spaces();
                if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
                code_->push_back({Op::SetVec, statementLine, property, static_cast<float>(component)});
                return true;
            }
        }
        if (separator != std::string::npos) {
            const auto alias = moduleAliases_.find(resolved.substr(0, separator));
            if (alias != moduleAliases_.end()) resolved = alias->second + resolved.substr(separator);
        }
        if (const size_t dot = resolved.find('.'); dot != std::string::npos) {
            const std::string module = resolved.substr(0, dot);
            const std::string property = resolved.substr(dot + 1);
            int kind = 0;
            std::string hostError;
            const bool named = rules_.namedProperty && rules_.namedProperty(module, property, kind, hostError);
            if (!named && !hostError.empty()) return fail(hostError, statementLine);
            if (named) {
                spaces();
                const size_t start = position_;
                while (position_ < source_.size() &&
                       (std::isalnum(static_cast<unsigned char>(source_[position_])) || source_[position_] == '_'))
                    ++position_;
                const std::string fieldName = source_.substr(start, position_ - start);
                const AsterExposedField* exposed = nullptr;
                for (const AsterExposedField& field : program_.fields)
                    if (field.name == fieldName) exposed = &field;
                if (kind == 1) { // an object property: a field name or any id expression
                    if (exposed && (exposed->type == AsterFieldType::Float || exposed->type == AsterFieldType::Bool))
                        return fail(resolved + " needs an object field or a value that holds an object id.",
                                    statementLine);
                    if (exposed && exposed->type == AsterFieldType::Object) {
                        spaces();
                        if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
                        Instruction instruction{Op::SetObjectProperty, statementLine, resolved};
                        instruction.objectField = fieldName;
                        code_->push_back(std::move(instruction));
                        return true;
                    }
                    position_ = start;
                    if (!expression()) return false;
                    spaces();
                    if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
                    code_->push_back({Op::SetObjectValue, statementLine, resolved});
                    return true;
                }
                if (kind == 2) { // a Player Locomotion clip slot
                    if (!isClipField(fieldName))
                        return fail(resolved + " needs a clip field (declare 'expose clip " +
                                    (fieldName.empty() ? std::string("name") : fieldName) +
                                    ";' and use its name).", statementLine);
                    if (code_ != &program_.code[0] || !conditions_.empty())
                        return fail(resolved + " is set when Play starts: put it at the top of the script or in on_start, "
                                    "outside any if.", statementLine);
                    for (const AsterClipSlot& existing : program_.clipSlots)
                        if (existing.slot == property)
                            return fail(resolved + " is already set on line " + std::to_string(existing.line) + ".",
                                        statementLine);
                    spaces();
                    if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
                    program_.clipSlots.push_back({property, fieldName, statementLine});
                    return true;
                }
            }
        }
        if (const size_t dot = resolved.find('.'); dot != std::string::npos) {
            std::string hostError;
            if (rules_.property && !rules_.property(resolved.substr(0, dot), resolved.substr(dot + 1), true, hostError))
                return fail(hostError, statementLine);
        }
        if (separator == std::string::npos && !classStack_.empty() && hasField(classStack_.back(), resolved)) {
            code_->push_back({Op::LoadSlot, statementLine, {}, 0.0f}); // this
            spaces();
            if (!expression()) return false;
            spaces();
            if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
            if (fieldType(classStack_.back(), resolved) == AsterValueType::Bool) emit(Op::Truth);
            code_->push_back({Op::SetField, statementLine, resolved});
            return true;
        }
        spaces();
        const size_t expressionStart = position_;
        if (!expression()) return false;
        const bool recordProperty = separator != std::string::npos && !inFunction_;
        if (recordProperty) record(resolved, expressionStart, statementLine);
        spaces();
        if (!take(';')) return fail("Expected ';' after assignment.", statementLine);
        if (recordProperty) program_.assignments.back().statementSpan.end = position_;
        const int slot = separator == std::string::npos ? slotIndex(resolved) : -1;
        if (slot >= 0) {
            AsterValueType slotType = AsterValueType::Float;
            if (declaredType(resolved, slotType) && slotType == AsterValueType::Bool) emit(Op::Truth);
            code_->push_back({Op::StoreSlot, statementLine, {}, static_cast<float>(slot)});
            return true;
        }
        if (separator == std::string::npos) {
            // Exposed fields are variables too: object fields hold a scene id
            if (slotIndex(resolved) < 0) {
                for (const AsterExposedField& field : program_.fields) {
                    if (field.name != resolved) continue;
                    if (field.type == AsterFieldType::Object) {
                        code_->push_back({Op::StoreObject, statementLine, resolved});
                        return true;
                    }
                    if (field.type == AsterFieldType::Clip)
                        return fail("A clip field is set in the Inspector, not by a script.", statementLine);
                    break; // a float, bool or string field: an ordinary variable
                }
            }
            AsterValueType type = AsterValueType::Float;
            const std::string instanceType = instanceClass(resolved);
            const bool instance = !instanceType.empty();
            if (!instance && !declaredType(resolved, type))
                return fail("'" + resolved + "' is not declared. Declare it first: float " + resolved +
                            " = ...;", statementLine);
            if (!instance) convertTo(type);
            if (instance && isStructName(instanceType)) code_->push_back({Op::CopyValue, statementLine});
            code_->push_back({Op::Store, statementLine, std::move(resolved)});
            return true;
        }
        code_->push_back({Op::SetProperty, statementLine, std::move(resolved)});
        return true;
    }

    // Package names are lowercase, class names mostly are not
    static bool sameName(const std::string& a, const std::string& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
            return std::tolower(x) == std::tolower(y);
        });
    }

    // Parses another source file as part of this program (a static module), then comes back.
    bool includeSource(const std::string& text, const std::string& path) {
        const std::string savedSource = source_;
        const size_t savedPosition = position_;
        const size_t savedLine = line_;
        const std::filesystem::path savedPath = path_;
        source_ = text;
        position_ = 0;
        line_ = 1;
        path_ = std::filesystem::u8path(path);
        bool ok = true;
        while (ok) {
            skipWhitespaceAndComments();
            if (failed_ || position_ >= source_.size()) break;
            ok = statement();
        }
        source_ = savedSource;
        position_ = savedPosition;
        line_ = savedLine;
        path_ = savedPath;
        return ok;
    }

    bool includeStatement(size_t statementLine) {
        spaces();
        const bool quoted = take('"');
        std::string module, member;
        if (quoted) {
            const size_t beginning = position_;
            while (position_ < source_.size() && source_[position_] != '"' && source_[position_] != '\n')
                ++position_;
            const std::string path = source_.substr(beginning, position_ - beginning);
            if (!take('"')) return fail("Expected a quoted script path.", statementLine);
            const auto asset = std::filesystem::u8path(path).lexically_normal();
            if (asset.empty() || asset.has_root_path() || *asset.begin() == ".." || asset.extension() != ".ascript")
                return fail("Use a project-relative .ascript path.", statementLine);
            const auto normalized = asset.generic_u8string();
            module.assign(normalized.begin(), normalized.end());
        } else {
            module = identifier();
            if (module.empty()) return fail("Expected a module or script name after include.", statementLine);
            if (!qualifiedTail(member)) return false;
        }
        const bool builtin = !quoted && member.empty() &&
            std::find(rules_.names.begin(), rules_.names.end(), module) != rules_.names.end();
        if (!builtin && blockDepth_) return fail("Script imports must be at top level.", statementLine);
        spaces();
        std::string target;
        if (!builtin && keywordAtPosition("from")) {
            position_ += 4;
            spaces();
            target = identifier();
            if (target.empty()) return fail("Expected an exposed object field after 'from'.", statementLine);
            spaces();
        }
        std::string alias = member.empty() ? module : member.substr(member.find_last_of('.') + 1);
        if (quoted || (position_ < source_.size() && source_[position_] != ';')) {
            if (identifier() != "as") return fail("Expected 'as' and an import alias.", statementLine);
            spaces();
            alias = identifier();
            if (alias.empty()) return fail("Expected an import alias after 'as'.", statementLine);
        }
        spaces();
        if (!take(';')) return fail("Expected ';' after include statement.", statementLine);
        if (reservedWord(alias)) return fail("'" + alias + "' is a reserved word.", statementLine);
        if (moduleAliases_.contains(alias) || program_.imports.contains(alias) || program_.members.contains(alias))
            return fail("Module alias '" + alias + "' is already in use.", statementLine);
        if (isClipField(alias)) return fail("'" + alias + "' is already a clip field.", statementLine);
        // A static module (an installed package): `include demo.lib as lib;` - the full dotted
        // name is tried before the name is read as a script and its member
        if (!builtin && !quoted && target.empty() && rules_.resolveModule) {
            const std::string fullName = member.empty() ? module : module + "." + member;
            std::string text, resolvedPath, error;
            if (rules_.resolveModule(fullName, text, resolvedPath, error)) {
                if (std::find(includeStack_.begin(), includeStack_.end(), resolvedPath) != includeStack_.end())
                    return fail("Circular include of '" + fullName + "'.", statementLine);
                includeStack_.push_back(resolvedPath);
                namespaceStack_.push_back(namespaceStack_.empty() ? alias : namespaceStack_.back() + "." + alias);
                packages_.push_back({fullName.substr(fullName.find_last_of('.') + 1), namespaceStack_.size()});
                const bool ok = includeSource(text, resolvedPath);
                packages_.pop_back();
                namespaceStack_.pop_back();
                includeStack_.pop_back();
                return ok;
            }
            if (!error.empty()) return fail(error, statementLine);
        }
        if (!builtin) {
            if (std::any_of(program_.fields.begin(), program_.fields.end(), [&](const auto& field) { return field.name == alias; }))
                return fail("'" + alias + "' is already an exposed field.", statementLine);
            program_.imports.emplace(alias, AsterProgram::Import{
                std::move(module), std::move(member), std::move(target), statementLine});
            return true;
        }
        moduleAliases_[alias] = module;
        declareHostClasses(module, alias);
        if (std::find(program_.modules.begin(), program_.modules.end(), module) == program_.modules.end())
            program_.modules.push_back(module);
        return true;
    }

    static std::string trimmed(std::string text) {
        while (!text.empty() && isSpace(text.back())) text.pop_back();
        size_t start = 0;
        while (start < text.size() && isSpace(text[start])) ++start;
        return text.substr(start);
    }

    AsterSpan trimmedSpan(size_t begin, size_t end) const {
        while (end > begin && isSpace(source_[end - 1])) --end;
        while (begin < end && isSpace(source_[begin])) ++begin;
        return {begin, end};
    }

    void record(const std::string& target, size_t expressionStart, size_t statementLine) {
        AsterAssignment assignment{target, trimmed(source_.substr(expressionStart, position_ - expressionStart)),
                                   conditions_, phase_,
                                   statementLine};
        assignment.expressionSpan = trimmedSpan(expressionStart, position_);
        assignment.statementSpan = {statementStart_, position_};
        assignment.conditionSpans = conditionSpans_;
        program_.assignments.push_back(std::move(assignment));
    }

    bool setSliderStatement(size_t statementLine) {
        spaces();
        if (!take('(')) return fail("Expected '(' after set_slider.", statementLine);
        spaces();
        if (!take('"')) return fail("Expected a quoted slider name.", statementLine);
        std::string name;
        while (position_ < source_.size() && source_[position_] != '"') {
            const char c = source_[position_++];
            if (c == '\n') return fail("Slider names cannot span lines.", statementLine);
            name.push_back(c);
        }
        if (!take('"')) return fail("Unterminated slider name.", statementLine);
        spaces();
        if (!take(',')) return fail("Expected ',' after slider name.", statementLine);
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(')')) return fail("Expected ')' after slider value.", statementLine);
        spaces();
        if (!take(';')) return fail("Expected ';' after set_slider statement.", statementLine);
        code_->push_back({Op::SetProperty, statementLine, std::move(name)});
        return true;
    }

    // timer("name", seconds);   starts or restarts a named timer (timerFinished reads it)
    bool timerStatement(size_t statementLine) {
        spaces();
        if (!take('(')) return fail("Expected '(' after timer.", statementLine);
        spaces();
        if (!take('"')) return fail("Expected a quoted timer name.", statementLine);
        std::string name;
        while (position_ < source_.size() && source_[position_] != '"') {
            const char c = source_[position_++];
            if (c == '\n') return fail("Timer names cannot span lines.", statementLine);
            name.push_back(c);
        }
        if (!take('"')) return fail("Unterminated timer name.", statementLine);
        if (name.empty()) return fail("A timer needs a name.", statementLine);
        spaces();
        if (!take(',')) return fail("Expected ',' after the timer name.", statementLine);
        spaces();
        if (!expression()) return false;
        spaces();
        if (!take(')')) return fail("Expected ')' after the timer duration.", statementLine);
        spaces();
        if (!take(';')) return fail("Expected ';' after timer statement.", statementLine);
        code_->push_back({Op::StartTimer, statementLine, std::move(name)});
        return true;
    }

    bool isClipField(const std::string& name) const {
        for (const auto& field : program_.fields)
            if (field.name == name && field.type == AsterFieldType::Clip) return true;
        return false;
    }

    // Index of `name` among the parameters of the function being parsed (-1 = not a parameter)
    int parameterIndex(const std::string& name) const {
        if (functionParams_.empty()) return -1;
        const auto& params = functionParams_.back();
        for (size_t i = 0; i < params.size(); ++i)
            if (params[i].name == name) return static_cast<int>(i);
        return -1;
    }

    // The frame slot of a parameter or local visible here, innermost local first (-1 = neither)
    int slotIndex(const std::string& name) const {
        for (auto scope = localScopes_.rbegin(); scope != localScopes_.rend(); ++scope)
            for (auto entry = scope->rbegin(); entry != scope->rend(); ++entry)
                if (entry->name == name) return entry->slot;
        return parameterIndex(name);
    }

    // The declared type of a variable, parameter or local (false when the name is none of them)
    bool declaredType(const std::string& name, AsterValueType& type) const {
        for (auto scope = localScopes_.rbegin(); scope != localScopes_.rend(); ++scope)
            for (auto entry = scope->rbegin(); entry != scope->rend(); ++entry)
                if (entry->name == name) {
                    type = entry->type;
                    return true;
                }
        if (!functionParams_.empty())
            for (const AsterParam& param : functionParams_.back())
                if (param.name == name) {
                    type = param.type;
                    return true;
                }
        const auto member = program_.members.find(name);
        if (member != program_.members.end() && member->second.kind == AsterProgram::Member::Kind::Variable) {
            type = member->second.type;
            return true;
        }
        // Exposed fields are variables of the script too
        for (const AsterExposedField& field : program_.fields)
            if (field.name == name) {
                type = field.type == AsterFieldType::Float ? AsterValueType::Float :
                       field.type == AsterFieldType::Bool ? AsterValueType::Bool :
                       field.type == AsterFieldType::Object ? AsterValueType::Object : AsterValueType::String;
                return true;
            }
        return false;
    }

    AsterProgram::Class* findClass(const std::string& name) {
        for (AsterProgram::Class& type : program_.classes)
            if (type.name == name) return &type;
        return nullptr;
    }

    std::string parentOf(const std::string& className) {
        const AsterProgram::Class* type = findClass(className);
        return type ? type->parent : std::string();
    }

    bool hasField(const std::string& className, const std::string& field) {
        for (std::string name = className; !name.empty();) {
            const AsterProgram::Class* type = findClass(name);
            if (!type) return false;
            if (std::find(type->fields.begin(), type->fields.end(), field) != type->fields.end()) return true;
            name = type->parent;
        }
        return false;
    }

    bool memberIsBool(const std::string& qualified) const {
        const auto member = program_.members.find(qualified);
        return member != program_.members.end() && member->second.kind == AsterProgram::Member::Kind::Variable &&
               member->second.type == AsterValueType::Bool;
    }

    // The declared type of a class's field (its own or a parent's)
    AsterValueType fieldType(const std::string& className, const std::string& field) {
        for (std::string name = className; !name.empty(); name = parentOf(name)) {
            const auto member = program_.members.find(name + "." + field);
            if (member != program_.members.end() && member->second.kind == AsterProgram::Member::Kind::Variable)
                return member->second.type;
        }
        return AsterValueType::Float;
    }

    bool hasMethod(const std::string& className, const std::string& method) {
        for (std::string name = className; !name.empty();) {
            const AsterProgram::Class* type = findClass(name);
            if (!type) return false;
            if (std::find(type->methods.begin(), type->methods.end(), method) != type->methods.end()) return true;
            name = type->parent;
        }
        return false;
    }

    bool isInterface(const std::string& name) {
        const AsterProgram::Class* type = findClass(name);
        return type && type->interfaceType;
    }

    bool isStructName(const std::string& className) const { return isStructClass(program_, className); }

    bool isStringField(const std::string& name) const {
        return std::any_of(program_.fields.begin(), program_.fields.end(), [&](const AsterExposedField& field) {
            return field.name == name && field.type == AsterFieldType::String;
        });
    }

    bool isExposedField(const std::string& name) const {
        return std::any_of(program_.fields.begin(), program_.fields.end(),
                           [&](const AsterExposedField& field) { return field.name == name; });
    }

    // The method a class (or one of its parents) implements, if any
    const AsterProgram::Member* findMethod(const std::string& className, const std::string& method) {
        for (std::string name = className; !name.empty();) {
            const auto found = program_.members.find(name + "." + method);
            if (found != program_.members.end() &&
                found->second.kind == AsterProgram::Member::Kind::Function)
                return &found->second;
            const AsterProgram::Class* type = findClass(name);
            name = type ? type->parent : std::string();
        }
        return nullptr;
    }

    // Does a class implement an interface (on its chain or its parents')?
    bool implements(const std::string& className, const std::string& interfaceName) {
        for (std::string name = className; !name.empty();) {
            const AsterProgram::Class* type = findClass(name);
            if (!type) return false;
            if (std::find(type->interfaces.begin(), type->interfaces.end(), interfaceName) != type->interfaces.end())
                return true;
            name = type->parent;
        }
        return false;
    }

    // Does a class derive from another (itself included)?
    bool isDerived(const std::string& className, const std::string& base) {
        for (std::string name = className; !name.empty();) {
            if (name == base) return true;
            const AsterProgram::Class* type = findClass(name);
            name = type ? type->parent : std::string();
        }
        return false;
    }

    // Every interface method is implemented (inherited methods count) with the same arity
    bool checkInterfaces(const std::string& className, size_t line) {
        const AsterProgram::Class* type = findClass(className);
        if (!type) return true;
        for (const std::string& interfaceName : type->interfaces) {
            const AsterProgram::Class* contract = findClass(interfaceName);
            if (!contract) continue;
            for (const std::string& method : contract->methods) {
                const auto signature = program_.members.find(interfaceName + "." + method);
                const AsterProgram::Member* implementation = findMethod(className, method);
                if (!implementation)
                    return fail("'" + className + "' does not implement '" + interfaceName + "." + method + "'.", line);
                if (signature != program_.members.end() &&
                    implementation->params.size() != signature->second.params.size())
                    return fail("'" + className + "." + method + "' takes " +
                                std::to_string(signature->second.params.size()) + " argument(s) to implement '" +
                                interfaceName + "." + method + "'.", line);
            }
        }
        return true;
    }

    // The class of an instance variable visible here ("this" is the running method's instance)
    std::string instanceClass(const std::string& name) const {
        if (name == "this" && !classStack_.empty()) return classStack_.back();
        if (!functionParams_.empty())
            for (const AsterParam& param : functionParams_.back())
                if (param.name == name) return param.className;
        for (auto scope = instanceScopes_.rbegin(); scope != instanceScopes_.rend(); ++scope) {
            const auto found = scope->find(name);
            if (found != scope->end()) return found->second;
        }
        const auto member = instanceMembers_.find(name);
        return member == instanceMembers_.end() ? std::string() : member->second;
    }

    // Pushes an instance's value (a parameter or local slot, else a variable)
    void emitReceiverLoad(const std::string& name, size_t line) {
        if (const int slot = slotIndex(name); slot >= 0)
            code_->push_back({Op::LoadSlot, line, {}, static_cast<float>(slot)});
        else if (hostObjects_.contains(name)) {
            Instruction instruction{Op::HostObject, line, name.substr(name.find_last_of('.') + 1)};
            instruction.objectField = instanceClass(name);
            code_->push_back(std::move(instruction));
        } else
            code_->push_back({Op::Load, line, name});
    }

    void spaces() { while (position_ < source_.size() && (source_[position_] == ' ' || source_[position_] == '\t' || source_[position_] == '\r')) ++position_; }
    bool take(char c) { if (position_ < source_.size() && source_[position_] == c) { ++position_; return true; } return false; }
    bool fail(const std::string& message, size_t line = 0) {
        failed_ = true;
        output_.clear(); // Discard all instructions when compilation fails.
        output_.push_back({AsterLogLevel::Error, message, path_, line ? line : line_});
        return false;
    }

    std::string source_;
    std::filesystem::path path_;
    std::vector<AsterLogEntry>& output_;
    AsterProgram& program_;
    std::vector<Instruction>* code_;
    AsterScriptPhase phase_ = AsterScriptPhase::Start;
    std::vector<std::string> markerParams_; // on_event's declared parameters ("value" [, "extra"])
    std::vector<std::vector<AsterParam>> functionParams_; // parameters of the functions being parsed
    std::vector<std::string> classStack_; // the class whose method is being parsed
    std::vector<std::string> namespaceStack_; // open namespace prefixes ("mygame.hud")
    struct OpenPackage {
        std::string name; // the last part of the name it was included by
        size_t depth;     // namespaceStack_'s size at its top level
    };
    std::vector<OpenPackage> packages_; // the static modules being compiled in, outermost first
    static constexpr const char* kConstExposed =
        "An exposed field is set in the Inspector, so it cannot be const.";
    std::unordered_map<std::string, float> enumValues_; // "Cue.Wave" -> 0 (compile-time constants)
    std::unordered_set<std::string> constantInstances_; // top level: const Name door = new Name();
    std::unordered_set<std::string> hostObjects_; // objects a module always has: "Ui.objective"
    std::vector<std::string> includeStack_; // static module paths being included (cycle check)
    std::unordered_map<std::string, std::string> instanceMembers_; // top level: instance name -> class
    std::vector<std::unordered_map<std::string, std::string>> instanceScopes_; // per block
    // Locals of the callback or function being parsed: one frame of float slots shared with its
    // parameters (parameters first), one name list per block scope.
    std::vector<std::vector<LocalSlot>> localScopes_;
    int localSlots_ = 0;
    int handlerDepth_ = 0; // open try handlers, for break / continue
    // Jumps waiting for their loop's exit (break) or step (continue) address
    struct LoopJumps {
        std::vector<size_t> breaks;
        std::vector<size_t> continues;
        int handlerDepth = 0; // try handlers open when the loop began (break / continue close them)
    };
    std::vector<LoopJumps> loops_;
    const AsterModuleRules& rules_; // the host's module surface
    bool inFunction_ = false;
    bool returnsBool_ = false; // the function being parsed was declared `bool name(...)`
    size_t blockDepth_ = 0;
    std::unordered_map<std::string, std::string> moduleAliases_;
    std::vector<std::string> conditions_;
    std::vector<AsterSpan> conditionSpans_;
    size_t statementStart_ = 0;
    bool failed_ = false;
    size_t position_ = 0;
    size_t line_ = 1;
};
}

static bool runCode(const AsterProgram& program, const std::vector<Instruction>& code, AsterScriptState& state,
                    float deltaTime, const AsterScriptBindings& bindings, std::vector<AsterLogEntry>& output,
                    AsterScriptExecution* sharedExecution = nullptr, float* result = nullptr,
                    std::vector<float>* parameters = nullptr);

std::shared_ptr<const AsterProgram> AsterScriptCompiler::compile(const std::filesystem::path& path,
                                                                 std::vector<AsterLogEntry>& output,
                                                                 const AsterModuleRules& modules) {
    output.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        output.push_back({AsterLogLevel::Error, "Could not open script file.", path, 0});
        return {};
    }
    std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (file.bad()) {
        output.push_back({AsterLogLevel::Error, "Could not read script file.", path, 0});
        return {};
    }
    return compileSource(std::move(source), path, output, modules);
}

std::shared_ptr<const AsterProgram> AsterScriptCompiler::compileSource(std::string source, const std::filesystem::path& path,
                                                                       std::vector<AsterLogEntry>& output,
                                                                       const AsterModuleRules& modules) {
    output.clear();
    if (source.starts_with("\xEF\xBB\xBF")) source.erase(0, 3);
    auto program = std::make_shared<AsterProgram>();
    program->path = path;
    program->source = source;
    if (!Compiler(std::move(source), path, output, *program, modules).run()) return {};
    return program;
}

const std::string& AsterScriptCompiler::source(const AsterProgram& program) { return program.source; }
AsterBlockEnds AsterScriptCompiler::blockEnds(const AsterProgram& program) { return program.blockEnds; }
bool AsterScriptCompiler::hasCallback(const AsterProgram& program, AsterScriptPhase phase) {
    return program.callbacks[static_cast<size_t>(phase)];
}

bool AsterScriptCompiler::dispatchTriggerBoundary(const AsterProgram& program, AsterScriptState& state,
                                                  bool& wasInside, bool inside, const AsterScriptBindings& bindings,
                                                  std::vector<AsterLogEntry>& output) {
    if (wasInside == inside) return true;
    wasInside = inside;
    return execute(program, state, inside ? AsterScriptPhase::Enter : AsterScriptPhase::Exit, 0.0f, bindings, output);
}

const std::vector<AsterExposedField>& AsterScriptCompiler::exposedFields(const AsterProgram& program) {
    return program.fields;
}

const std::vector<AsterAssignment>& AsterScriptCompiler::assignments(const AsterProgram& program) {
    return program.assignments;
}

const std::vector<std::string>& AsterScriptCompiler::modules(const AsterProgram& program) {
    return program.modules;
}

void AsterScriptCompiler::setText(AsterScriptState& state, const std::string& name, const std::string& text) {
    state.variables[name] = makeString(state, text);
}

bool AsterScriptCompiler::getText(const AsterScriptState& state, const std::string& name, std::string& text) {
    const auto found = state.variables.find(name);
    uint32_t index = 0;
    if (found == state.variables.end() || !stringIndex(found->second, index) || index >= state.strings.size()) return false;
    text = state.strings[index];
    return true;
}

void AsterScriptCompiler::setVariable(AsterScriptState& state, const std::string& name, float value) {
    const auto known = state.variables.find(name);
    if (known != state.variables.end())
        if (AsterInstance* instance = instanceFrom(known->second, state); instance && !instance->hostClass.empty()) {
            instance->hostObject = value; // an exposed Ui.Text: the number of the one that was chosen
            return;
        }
    state.variables[name] = value;
}

void AsterScriptCompiler::initializeFields(const AsterProgram& program, AsterScriptState& state) {
    for (const auto& [name, member] : program.members) {
        if (member.kind != AsterProgram::Member::Kind::Variable) continue;
        // Class fields keep their literal static default; top-level ones start at 0 (or "") and
        // the initializer code below sets them.
        const float first = member.type == AsterValueType::String ? makeString(state, "") : member.initial;
        if (member.constant) state.variables[name] = first; // not what an earlier version of the script left there
        else state.variables.try_emplace(name, first);
    }
    for (const auto& field : program.fields) {
        if (field.type == AsterFieldType::Float || field.type == AsterFieldType::Bool)
            state.variables.try_emplace(field.name, field.defaultValue);
        else if (field.type == AsterFieldType::String)
            state.variables.try_emplace(field.name, makeString(state, field.defaultText));
        else if (field.type == AsterFieldType::Clip) state.clips.try_emplace(field.name, "");
        else if (field.type == AsterFieldType::HostObject) {
            if (state.variables.contains(field.name)) continue;
            AsterInstance empty; // the host says which object it is (asterSetVariable)
            empty.hostClass = field.defaultText;
            for (const AsterProgram::Class& type : program.classes)
                if (type.host == empty.hostClass) empty.className = type.name;
            state.instances.push_back(std::move(empty));
            state.variables[field.name] = instanceValue(static_cast<uint32_t>(state.instances.size() - 1));
        }
        else state.objectReferences.try_emplace(field.name, "");
    }
    // Member initializer expressions, in declaration order (the host overrides them afterwards)
    if (!program.initializers.empty()) {
        AsterScriptExecution execution;
        std::vector<AsterLogEntry> logs;
        runCode(program, program.initializers, state, 0.0f, AsterScriptBindings{}, logs, &execution);
    }
}

bool AsterScriptCompiler::execute(const AsterProgram& program, AsterScriptState& state, AsterScriptPhase phase,
                                  float deltaTime, const SliderSetter& setter, std::vector<AsterLogEntry>& output,
                                  const ObjectSetter& objectSetter) {
    AsterScriptBindings bindings;
    bindings.set = setter;
    bindings.setObject = objectSetter;
    return execute(program, state, phase, deltaTime, bindings, output);
}

bool AsterScriptCompiler::execute(const AsterProgram& program, AsterScriptState& state, AsterScriptPhase phase,
                                  float deltaTime, const AsterScriptBindings& bindings, std::vector<AsterLogEntry>& output) {
    if (phase == AsterScriptPhase::Start) {
        bool importsOk = true;
        AsterScriptExecution execution;
        for (const auto& [alias, imported] : program.imports) {
            float unused = 0.0f;
            std::string error;
            if (!bindings.accessScript ||
                !bindings.accessScript(imported.script, imported.member, imported.target, AsterMemberAccess::Resolve,
                                       unused, 0.0f, execution, output, error)) {
                if (error.empty()) error = "Import '" + alias + "' requires an attached script context.";
                output.push_back({AsterLogLevel::Error, std::move(error), program.path, imported.line});
                importsOk = false;
            }
        }
        if (!importsOk) return false;
    }
    return runCode(program, program.code[static_cast<size_t>(phase)], state, deltaTime,
                   bindings, output);
}

const std::vector<AsterState>& AsterScriptCompiler::states(const AsterProgram& program) { return program.states; }
const std::vector<AsterClipSlot>& AsterScriptCompiler::clipSlots(const AsterProgram& program) { return program.clipSlots; }
const std::vector<AsterTransition>& AsterScriptCompiler::transitions(const AsterProgram& program) {
    return program.transitions;
}

bool AsterScriptCompiler::updateStates(const AsterProgram& program, AsterScriptState& state, float deltaTime,
                                       const AsterScriptBindings& bindings, std::vector<AsterLogEntry>& output) {
    if (program.states.empty()) return true;
    auto enter = [&](int index, float fade, size_t line) {
        std::string error;
        const AsterState& entered = program.states[static_cast<size_t>(index)];
        if (!bindings.enterState || !bindings.enterState(entered.name, entered.clip, fade, error)) {
            output.push_back({AsterLogLevel::Error, error.empty() ? "The state machine needs the player character." : error,
                              program.path, line});
            return false;
        }
        state.currentState = index;
        state.stateTime = 0.0f;
        return true;
    };
    if (state.currentState < 0 || state.currentState >= static_cast<int>(program.states.size()))
        return enter(0, 0.0f, program.states.front().line);
    state.stateTime += deltaTime;
    const std::string& current = program.states[static_cast<size_t>(state.currentState)].name;
    for (size_t i = 0; i < program.transitions.size(); ++i) {
        const AsterTransition& t = program.transitions[i];
        if ((t.from != current && t.from != "any") || t.to == current) continue;
        if (!runCode(program, program.transitionCode[i], state, deltaTime, bindings, output)) return false;
        if (state.stack.empty() || state.stack.back() == 0.0f) continue;
        for (size_t s = 0; s < program.states.size(); ++s) {
            if (program.states[s].name != t.to) continue;
            if (!enter(static_cast<int>(s), t.fade, t.line)) return false;
            if (t.clip.empty()) return true;
            std::string error;
            if (!bindings.playTransitionClip || !bindings.playTransitionClip(t.clip, t.fade, error)) {
                output.push_back({AsterLogLevel::Error, error.empty() ? "Transition clips need the player character." : error,
                                  program.path, t.line});
                return false;
            }
            return true;
        }
    }
    return true;
}

void AsterScriptCompiler::advanceTimers(AsterScriptState& state, float deltaTime) {
    if (!std::isfinite(deltaTime) || deltaTime <= 0.0f) return;
    for (auto& [name, remaining] : state.timers) remaining -= deltaTime;
}

static bool runCode(const AsterProgram& program, const std::vector<Instruction>& code, AsterScriptState& state,
                    float deltaTime, const AsterScriptBindings& bindings, std::vector<AsterLogEntry>& output,
                    AsterScriptExecution* sharedExecution, float* result, std::vector<float>* parameters) {
    AsterScriptExecution entryExecution;
    auto& execution = sharedExecution ? *sharedExecution : entryExecution;
    std::vector<float> ownFrame; // callbacks have no arguments; locals still need a frame
    if (!parameters) parameters = &ownFrame;
    const auto& setter = bindings.set;
    const auto& objectSetter = bindings.setObject;
    std::vector<float> callStack;
    auto& stack = result ? callStack : state.stack;
    stack.clear();
    auto pop = [&]() {
        const float value = stack.back();
        stack.pop_back();
        return value;
    };
    // An error with a handler unwinds to it: the stack is restored, the message pushed and the
    // catch block runs - in this frame, or in a caller's when a called function failed.
    struct Handler {
        size_t target;
        size_t stackSize;
    };
    std::vector<Handler> handlers;
    size_t pc = 0;
    auto run = [&]() -> bool {
    for (; pc < code.size();) {
        const auto& i = code[pc++];
        auto fail = [&](std::string message) {
            output.push_back({AsterLogLevel::Error, std::move(message), program.path, i.line});
            return false;
        };
        if (execution.remaining == 0) return fail("Script instruction limit exceeded.");
        --execution.remaining;
        // The last `count` values on the stack, as a host function's arguments from `first` on
        auto popArguments = [&](std::vector<AsterScriptValue>& arguments, size_t first, size_t count) {
            for (size_t argument = first + count; argument-- > first;) {
                const float value = pop();
                uint32_t index = 0;
                AsterScriptValue& slot = arguments[argument];
                if (stringIndex(value, index)) {
                    slot.kind = AsterScriptValue::Kind::Text;
                    slot.text = textOf(state, value);
                } else if (vecIndex(value, index) || groupIndex(value, index) || instanceIndex(value, index)) {
                    return fail("Only numbers, strings and object references can be passed to a host function.");
                } else {
                    slot.kind = AsterScriptValue::Kind::Number;
                    slot.number = value;
                }
            }
            return true;
        };
        // Module.function, or Module.Class.member for an object the host keeps; its result becomes a value
        auto callHost = [&](const std::string& name, const std::vector<AsterScriptValue>& arguments, float& value) {
            if (!bindings.callHost) return fail("'" + name + "' is not available in this host.");
            const size_t dot = name.find('.');
            const std::string module = name.substr(0, dot);
            const std::string function = dot == std::string::npos ? name : name.substr(dot + 1);
            AsterScriptValue result;
            std::string error;
            if (!bindings.callHost(module, function, arguments, result, error))
                return fail(error.empty() ? "Host function '" + name + "' failed." : error);
            value = result.kind == AsterScriptValue::Kind::Text ? makeString(state, result.text) : result.number;
            return true;
        };
        auto pushHostObject = [&](const std::string& className, const std::string& maker,
                                  const std::vector<AsterScriptValue>& arguments) {
            const auto type = std::find_if(program.classes.begin(), program.classes.end(),
                [&](const AsterProgram::Class& value) { return value.name == className; });
            if (type == program.classes.end()) return fail("Unknown class '" + className + "'.");
            AsterInstance instance;
            instance.className = className;
            instance.hostClass = type->host;
            if (!callHost(type->host + "." + maker, arguments, instance.hostObject)) return false;
            state.instances.push_back(std::move(instance));
            stack.push_back(instanceValue(static_cast<uint32_t>(state.instances.size() - 1)));
            return true;
        };
        // An exposed field nothing was put in: false in a condition, and an error when it is used
        auto chosen = [&](const AsterInstance& instance) {
            return instance.hostObject != 0.0f || fail("No " + instance.hostClass + " was put in this exposed field.");
        };
        auto asTruth = [&] {
            if (const AsterInstance* instance = instanceFrom(stack.back(), state); instance && !instance->hostClass.empty())
                stack.back() = instance->hostObject != 0.0f ? 1.0f : 0.0f;
        };
        auto decide = [&] {
            asTruth();
            return plainNumber(stack.back()) || fail(kNotTruth);
        };
        auto numbered = [](float value) {
            AsterScriptValue argument;
            argument.number = value;
            return argument;
        };
        switch (i.op) {
        case Op::Literal: stack.push_back(i.value); break;
        case Op::LiteralString: stack.push_back(makeString(state, i.name)); break;
        case Op::DeltaTime: stack.push_back(deltaTime); break;
        case Op::EventValue: stack.push_back(state.eventValue); break;
        case Op::EventExtra: stack.push_back(state.eventExtra); break;
        case Op::StartTimer: {
            const float seconds = pop();
            if (!std::isfinite(seconds) || seconds < 0.0f)
                return fail("A timer needs a finite, non-negative duration.");
            state.timers[i.name] = seconds;
            break;
        }
        case Op::TimerFinished: {
            const auto timer = state.timers.find(i.name);
            const bool finished = timer != state.timers.end() && timer->second <= 0.0f;
            if (finished) state.timers.erase(timer); // read once: the next read sees it gone
            stack.push_back(finished ? 1.0f : 0.0f);
            break;
        }
        case Op::Math: {
            switch (static_cast<MathFn>(static_cast<int>(i.value))) {
            case MathFn::Abs: stack.back() = std::abs(stack.back()); break;
            case MathFn::Floor: stack.back() = std::floor(stack.back()); break;
            case MathFn::Ceil: stack.back() = std::ceil(stack.back()); break;
            case MathFn::Round: stack.back() = std::round(stack.back()); break;
            case MathFn::Sqrt: stack.back() = std::sqrt(stack.back()); break;
            case MathFn::Sin: stack.back() = std::sin(stack.back()); break;
            case MathFn::Cos: stack.back() = std::cos(stack.back()); break;
            case MathFn::Tan: stack.back() = std::tan(stack.back()); break;
            case MathFn::Sign:
                stack.back() = stack.back() > 0.0f ? 1.0f : stack.back() < 0.0f ? -1.0f : 0.0f;
                break;
            case MathFn::Min: { const float other = pop(); stack.back() = std::min(stack.back(), other); break; }
            case MathFn::Max: { const float other = pop(); stack.back() = std::max(stack.back(), other); break; }
            case MathFn::Atan2: { const float x = pop(); stack.back() = std::atan2(stack.back(), x); break; }
            case MathFn::Pow: {
                const float exponent = pop();
                stack.back() = std::pow(stack.back(), exponent);
                break;
            }
            case MathFn::Mod: { const float divisor = pop(); stack.back() = std::fmod(stack.back(), divisor); break; }
            case MathFn::Clamp: {
                const float high = pop(), low = pop();
                stack.back() = std::clamp(stack.back(), std::min(low, high), std::max(low, high));
                break;
            }
            case MathFn::Lerp: {
                const float t = pop(), to = pop();
                stack.back() = stack.back() + (to - stack.back()) * t;
                break;
            }
            case MathFn::Random: {
                static std::mt19937 generator{std::random_device{}()};
                static std::uniform_real_distribution<float> distribution(0.0f, 1.0f);
                stack.push_back(distribution(generator));
                break;
            }
            }
            break;
        }
        case Op::Load: {
            auto it = state.variables.find(i.name);
            if (it == state.variables.end()) return fail("Unknown variable '" + i.name + "'.");
            stack.push_back(it->second);
            break;
        }
        case Op::Store: {
            const auto declared = program.members.find(i.name);
            if ((declared != program.members.end() && declared->second.kind != AsterProgram::Member::Kind::Variable) ||
                (declared == program.members.end() && i.name.find('.') != std::string::npos))
                return fail("'" + i.name + "' is not a declared variable.");
            // Written above its declaration, where the compiler had not met it yet
            if (declared != program.members.end() && declared->second.constant && i.value == 0.0f)
                return fail("'" + i.name + "' is a constant and cannot be changed.");
            state.variables[i.name] = pop();
            break;
        }
        case Op::ReadScript:
        case Op::WriteScript:
        case Op::CallScript: {
            const auto access = i.op == Op::ReadScript ? AsterMemberAccess::Read :
                                i.op == Op::WriteScript ? AsterMemberAccess::Write : AsterMemberAccess::Call;
            float value = access == AsterMemberAccess::Write ? pop() : 0.0f;
            std::string error;
            if (!bindings.accessScript ||
                !bindings.accessScript(i.objectField, i.name, i.importTarget, access, value, deltaTime, execution, output, error))
                return fail(error.empty() ? "Cannot access '" + i.name + "' in '" + i.objectField + "'." : error);
            if (access != AsterMemberAccess::Write) stack.push_back(value);
            break;
        }
        case Op::CallLocal: {
            const auto member = program.members.find(i.name);
            if (member == program.members.end() || member->second.kind != AsterProgram::Member::Kind::Function)
                return fail("Unknown function '" + i.name + "'.");
            if (execution.depth >= 32) return fail("Script function call depth limit exceeded.");
            const size_t count = member->second.params.size();
            if (stack.size() < count) return fail("Not enough arguments for '" + i.name + "'.");
            const size_t first = i.value != 0.0f ? 1 : 0; // called on the class: an empty `this` comes first
            std::vector<float> arguments(first + count);
            for (size_t p = count; p-- > 0;) arguments[first + p] = pop();
            float value = 0.0f;
            ++execution.depth;
            const bool ok = runCode(program, member->second.code, state, deltaTime, bindings, output, &execution, &value,
                                    &arguments);
            --execution.depth;
            if (!ok) return false;
            stack.push_back(value);
            break;
        }
        case Op::CallMethod: {
            const size_t count = static_cast<size_t>(i.value); // the method's parameter count
            if (stack.size() < count + 1) return fail("Not enough arguments for method '" + i.name + "'.");
            std::vector<float> frame(count + 1);
            for (size_t p = count; p-- > 0;) frame[p + 1] = pop();
            frame[0] = pop(); // the receiver
            const AsterInstance* instance = instanceFrom(frame[0], state);
            if (!instance) return fail("The method '" + i.name + "' was called on a value that is not an instance.");
            const std::string function = i.objectField.empty() ? instance->className + "." + i.name : i.objectField;
            const auto member = program.members.find(function);
            if (member == program.members.end() || member->second.kind != AsterProgram::Member::Kind::Function)
                return fail("Unknown method '" + function + "'.");
            if (execution.depth >= 32) return fail("Script function call depth limit exceeded.");
            float value = 0.0f;
            ++execution.depth;
            const bool ok = runCode(program, member->second.code, state, deltaTime, bindings, output, &execution,
                                    &value, &frame);
            --execution.depth;
            if (!ok) return false;
            stack.push_back(value);
            break;
        }
        case Op::NewInstance: {
            const auto type = std::find_if(program.classes.begin(), program.classes.end(),
                [&](const AsterProgram::Class& value) { return value.name == i.name; });
            if (type == program.classes.end()) return fail("Unknown class '" + i.name + "'.");
            AsterInstance instance;
            instance.className = i.name;
            collectClassFields(program, i.name, instance);
            state.instances.push_back(std::move(instance));
            stack.push_back(instanceValue(static_cast<uint32_t>(state.instances.size() - 1)));
            break;
        }
        case Op::CopyValue: {
            AsterInstance* instance = instanceFrom(stack.back(), state);
            if (!instance || !isStructClass(program, instance->className)) break; // numbers and classes pass
            AsterInstance copy = *instance; // before push_back can move the heap
            copy.constant = false;
            state.instances.push_back(copy);
            stack.back() = instanceValue(static_cast<uint32_t>(state.instances.size() - 1));
            break;
        }
        case Op::MakeConstant: { // value 1: the vector may be another variable's, so lock a copy
            float& value = stack.back();
            if (AsterInstance* instance = instanceFrom(value, state)) {
                if (isStructClass(program, instance->className)) instance->constant = true;
            } else if (const AsterVec* vector = vecFrom(value, state)) {
                if (i.value != 0.0f && !vector->constant) {
                    const AsterVec copy = *vector;
                    state.vectors.push_back(copy);
                    value = vecValue(static_cast<uint32_t>(state.vectors.size() - 1));
                }
                vecFrom(value, state)->constant = true;
            } else if (uint32_t index = 0; groupIndex(value, index) && index < state.groups.size() &&
                                           !state.constantGroups.contains(index)) {
                std::vector<float> copy = state.groups[index];
                state.groups.push_back(std::move(copy));
                index = static_cast<uint32_t>(state.groups.size() - 1);
                state.constantGroups.insert(index);
                value = groupValue(index);
            }
            break;
        }
        case Op::LoadObject: {
            const auto found = state.objectReferences.find(i.name);
            if (found == state.objectReferences.end())
                return fail("Unknown object field '" + i.name + "'.");
            stack.push_back(makeString(state, found->second));
            break;
        }
        case Op::StoreObject: {
            uint32_t index = 0;
            const float value = pop();
            if (!stringIndex(value, index) || index >= state.strings.size())
                return fail("An object field takes an object value.");
            const auto found = state.objectReferences.find(i.name);
            if (found == state.objectReferences.end())
                return fail("Unknown object field '" + i.name + "'.");
            found->second = state.strings[index];
            break;
        }
        case Op::SetObjectValue: {
            uint32_t index = 0;
            const float value = pop();
            if (!stringIndex(value, index) || index >= state.strings.size())
                return fail("'" + i.name + "' takes an object value.");
            std::string setError;
            if (!objectSetter || !objectSetter(i.name, state.strings[index], setError))
                return fail(setError.empty() ? "Cannot set object property '" + i.name + "'." : setError);
            break;
        }
        case Op::GetField: {
            const AsterInstance* instance = instanceFrom(pop(), state);
            if (!instance) return fail("A field was read from a value that is not an instance.");
            if (!instance->hostClass.empty()) {
                float value = 0.0f;
                if (!chosen(*instance)) return false;
                if (!callHost(instance->hostClass + "." + i.name, {numbered(instance->hostObject)}, value)) return false;
                stack.push_back(value);
                break;
            }
            const auto field = instance->fields.find(i.name);
            if (field == instance->fields.end()) return fail("Unknown field '" + i.name + "'.");
            stack.push_back(field->second);
            break;
        }
        case Op::SetField: {
            if (stack.size() >= 2)
                if (const AsterInstance* instance = instanceFrom(stack[stack.size() - 2], state);
                    instance && !instance->hostClass.empty()) {
                    if (!chosen(*instance)) return false;
                    std::vector<AsterScriptValue> arguments{numbered(instance->hostObject), {}};
                    float ignored = 0.0f;
                    if (!popArguments(arguments, 1, 1)) return false;
                    pop();
                    if (!callHost(instance->hostClass + "." + i.name, arguments, ignored)) return false;
                    break;
                }
            const float value = pop();
            AsterInstance* instance = instanceFrom(pop(), state);
            if (!instance) return fail("A field was written on a value that is not an instance.");
            if (instance->constant) return fail("'" + i.name + "' belongs to a constant and cannot be changed.");
            instance->fields[i.name] = value;
            break;
        }
        case Op::MakeVec: {
            AsterVec vector;
            vector.z = pop();
            vector.y = pop();
            vector.x = pop();
            state.vectors.push_back(vector);
            stack.push_back(vecValue(static_cast<uint32_t>(state.vectors.size() - 1)));
            break;
        }
        case Op::GetVec: {
            const AsterVec* vector = vecFrom(pop(), state);
            if (!vector) return fail("A vector property was read from a value that is not a vector.");
            const int component = static_cast<int>(i.value);
            stack.push_back(component == 0 ? vector->x : component == 1 ? vector->y : vector->z);
            break;
        }
        case Op::SetVec: {
            const float value = pop();
            AsterVec* vector = vecFrom(pop(), state);
            if (!vector) return fail("A vector property was written on a value that is not a vector.");
            if (vector->constant)
                return fail("This vector is a constant and cannot be changed (make a new one: vec(v.x, v.y, v.z)).");
            const int component = static_cast<int>(i.value);
            (component == 0 ? vector->x : component == 1 ? vector->y : vector->z) = value;
            break;
        }
        case Op::VecLength: {
            const AsterVec* vector = vecFrom(pop(), state);
            if (!vector) return fail("length was read from a value that is not a vector.");
            stack.push_back(std::sqrt(vector->x * vector->x + vector->y * vector->y + vector->z * vector->z));
            break;
        }
        case Op::MakeGroup: {
            state.groups.emplace_back();
            stack.push_back(groupValue(static_cast<uint32_t>(state.groups.size() - 1)));
            break;
        }
        case Op::GroupAdd: {
            const float value = pop();
            std::vector<float>* values = groupFrom(stack.back(), state);
            if (!values) return fail("add was called on a value that is not a group.");
            if (constantGroup(stack.back(), state)) return fail(kConstantGroup);
            values->push_back(value);
            break;
        }
        case Op::GroupLength: {
            const std::vector<float>* values = groupFrom(pop(), state);
            if (!values) return fail("length was read from a value that is not a group.");
            stack.push_back(static_cast<float>(values->size()));
            break;
        }
        case Op::GroupGet: {
            const float index = pop();
            const std::vector<float>* values = groupFrom(pop(), state);
            if (!values) return fail("An index was read from a value that is not a group.");
            if (!std::isfinite(index) || index < 0.0f || index >= static_cast<float>(values->size()))
                return fail("Group index out of range.");
            stack.push_back((*values)[static_cast<size_t>(index)]);
            break;
        }
        case Op::GroupSet: {
            const float value = pop();
            const float index = pop();
            const float handle = pop();
            std::vector<float>* values = groupFrom(handle, state);
            if (!values) return fail("An index was written on a value that is not a group.");
            if (constantGroup(handle, state)) return fail(kConstantGroup);
            if (!std::isfinite(index) || index < 0.0f || index >= static_cast<float>(values->size()))
                return fail("Group index out of range.");
            (*values)[static_cast<size_t>(index)] = value;
            break;
        }
        case Op::GroupRemove: {
            const float index = pop();
            const float handle = pop();
            std::vector<float>* values = groupFrom(handle, state);
            if (!values) return fail("remove was called on a value that is not a group.");
            if (constantGroup(handle, state)) return fail(kConstantGroup);
            if (!std::isfinite(index) || index < 0.0f || index >= static_cast<float>(values->size()))
                return fail("Group index out of range.");
            values->erase(values->begin() + static_cast<size_t>(index));
            stack.push_back(handle); // the call leaves the group (a statement discards it)
            break;
        }
        case Op::GroupInsert: {
            const float value = pop();
            const float index = pop();
            const float handle = pop();
            std::vector<float>* values = groupFrom(handle, state);
            if (!values) return fail("insert was called on a value that is not a group.");
            if (constantGroup(handle, state)) return fail(kConstantGroup);
            if (!std::isfinite(index) || index < 0.0f || index > static_cast<float>(values->size()))
                return fail("Group index out of range.");
            values->insert(values->begin() + static_cast<size_t>(index), value);
            stack.push_back(handle);
            break;
        }
        case Op::GroupContains: {
            const float value = pop();
            const std::vector<float>* values = groupFrom(pop(), state);
            if (!values) return fail("contains was called on a value that is not a group.");
            bool found = false;
            for (const float element : *values) {
                bool equal = false;
                if (taggedEqual(element, value, equal) ? equal : element == value) {
                    found = true;
                    break;
                }
            }
            stack.push_back(found ? 1.0f : 0.0f);
            break;
        }
        case Op::StringLength: {
            uint32_t index = 0;
            const float value = pop();
            if (!stringIndex(value, index) || index >= state.strings.size())
                return fail("length was read from a value that is not a string.");
            stack.push_back(static_cast<float>(state.strings[index].size()));
            break;
        }
        case Op::StringIndex: {
            const float position = pop();
            uint32_t index = 0;
            const float value = pop();
            if (!stringIndex(value, index) || index >= state.strings.size())
                return fail("An index was read from a value that is not a string.");
            const std::string& text = state.strings[index];
            if (!std::isfinite(position) || position < 0.0f || position >= static_cast<float>(text.size()))
                return fail("String index out of range.");
            stack.push_back(makeString(state, std::string(1, text[static_cast<size_t>(position)])));
            break;
        }
        case Op::LoadSlot: {
            const size_t slot = static_cast<size_t>(i.value);
            if (slot >= parameters->size()) return fail("Unknown local variable or parameter.");
            stack.push_back((*parameters)[slot]);
            break;
        }
        case Op::StoreSlot: {
            const size_t slot = static_cast<size_t>(i.value);
            if (slot >= parameters->size()) return fail("Unknown local variable or parameter.");
            (*parameters)[slot] = pop();
            break;
        }
        case Op::DeclareLocal: {
            const size_t slot = static_cast<size_t>(i.value);
            if (parameters->size() <= slot) parameters->resize(slot + 1, 0.0f);
            (*parameters)[slot] = pop();
            break;
        }
        case Op::Discard: pop(); break;
        case Op::Return: *result = pop(); return true;
        case Op::TryBegin: handlers.push_back({i.target, stack.size()}); break;
        case Op::TryEnd: if (!handlers.empty()) handlers.pop_back(); break;
        case Op::Throw: return fail(textOf(state, pop()));
        case Op::SetObjectProperty: {
            const auto found = state.objectReferences.find(i.objectField);
            if (found == state.objectReferences.end()) return fail("Uninitialized object field '" + i.objectField + "'.");
            std::string error;
            if (!objectSetter || !objectSetter(i.name, found->second, error))
                return fail(error.empty() ? "Cannot set object property '" + i.name + "'." : error);
            break;
        }
        case Op::SetProperty: {
            const float value = pop();
            std::string error;
            if (setter && !setter(i.name, value, error))
                return fail(error.empty() ? "Could not set property '" + i.name + "'." : error);
            break;
        }
        case Op::GetProperty: {
            float value = 0.0f;
            std::string error;
            if (!bindings.get || !bindings.get(i.name, value, error))
                return fail(error.empty() ? "Cannot read property '" + i.name + "'." : error);
            if (!std::isfinite(value)) return fail("Property '" + i.name + "' is not a finite number.");
            stack.push_back(value);
            break;
        }
        case Op::HostCall: {
            const size_t count = static_cast<size_t>(i.value);
            std::vector<AsterScriptValue> arguments(count);
            float value = 0.0f;
            if (!popArguments(arguments, 0, count) || !callHost(i.name, arguments, value)) return false;
            stack.push_back(value);
            break;
        }
        case Op::NewHostObject: { // new Ui.Text(...)
            const size_t count = static_cast<size_t>(i.value);
            std::vector<AsterScriptValue> arguments(count);
            if (!popArguments(arguments, 0, count) || !pushHostObject(i.name, "new", arguments)) return false;
            break;
        }
        case Op::HostObject: { // Ui.objective: the same object every time
            const std::string key = i.objectField + "." + i.name;
            const auto known = state.hostObjects.find(key);
            if (known != state.hostObjects.end()) {
                stack.push_back(known->second);
                break;
            }
            if (!pushHostObject(i.objectField, i.name, {})) return false;
            state.hostObjects[key] = stack.back();
            break;
        }
        case Op::CallHostMethod: {
            const size_t count = static_cast<size_t>(i.value);
            std::vector<AsterScriptValue> arguments(count + 1);
            if (!popArguments(arguments, 1, count)) return false;
            const AsterInstance* instance = instanceFrom(pop(), state);
            if (!instance || instance->hostClass.empty())
                return fail("'" + i.name + "' was called on a value that is not an object with it.");
            if (!chosen(*instance)) return false;
            arguments[0] = numbered(instance->hostObject);
            float value = 0.0f;
            if (!callHost(instance->hostClass + "." + i.name, arguments, value)) return false;
            stack.push_back(value);
            break;
        }
        case Op::SetClipProperty: {
            const float value = pop();
            std::string error;
            if (!bindings.setClip || !bindings.setClip(i.objectField, i.name, value, error))
                return fail(error.empty() ? "Cannot set '" + i.objectField + "." + i.name + "'." : error);
            break;
        }
        case Op::GetClipProperty: {
            float value = 0.0f;
            std::string error;
            if (!bindings.getClip || !bindings.getClip(i.objectField, i.name, value, error))
                return fail(error.empty() ? "Cannot read '" + i.objectField + "." + i.name + "'." : error);
            stack.push_back(value);
            break;
        }
        case Op::Log: output.push_back({i.level, i.name, program.path, i.line}); break;
        case Op::LogValue: output.push_back({i.level, textOf(state, pop()), program.path, i.line}); break;
        case Op::Negate: stack.back() = -stack.back(); break;
        case Op::Not: asTruth(); stack.back() = stack.back() == 0.0f ? 1.0f : 0.0f; break;
        case Op::Truncate: stack.back() = std::trunc(stack.back()); break;
        case Op::Jump: pc = i.target; break;
        case Op::Truth:
            if (!decide()) return false;
            stack.back() = stack.back() != 0.0f ? 1.0f : 0.0f;
            break;
        case Op::JumpIfFalse:
            if (!decide()) return false;
            if (pop() == 0) pc = i.target;
            break;
        case Op::JumpIfTrue:
            if (!decide()) return false;
            if (pop() != 0) pc = i.target;
            break;
        case Op::Assert:
            if (!decide()) return false;
            if (pop() == 0.0f) return fail(i.name.empty() ? "Assertion failed." : "Assertion failed: " + i.name);
            break;
        default: {
            const float right = pop();
            float& left = stack.back();
            switch (i.op) {
            case Op::Add: {
                uint32_t index = 0;
                AsterVec* leftVec = vecFrom(left, state);
                AsterVec* rightVec = vecFrom(right, state);
                if (leftVec || rightVec) {
                    if (!leftVec || !rightVec) return fail("A vector adds only to another vector.");
                    const AsterVec a = *leftVec, b = *rightVec;
                    state.vectors.push_back({a.x + b.x, a.y + b.y, a.z + b.z});
                    left = vecValue(static_cast<uint32_t>(state.vectors.size() - 1));
                    break;
                }
                if (stringIndex(left, index) || stringIndex(right, index)) { // text concatenation
                    left = makeString(state, textOf(state, left) + textOf(state, right));
                    break;
                }
                left += right;
                break;
            }
            case Op::Subtract: {
                AsterVec* leftVec = vecFrom(left, state);
                AsterVec* rightVec = vecFrom(right, state);
                if (leftVec || rightVec) {
                    if (!leftVec || !rightVec) return fail("A vector subtracts only another vector.");
                    const AsterVec a = *leftVec, b = *rightVec;
                    state.vectors.push_back({a.x - b.x, a.y - b.y, a.z - b.z});
                    left = vecValue(static_cast<uint32_t>(state.vectors.size() - 1));
                    break;
                }
                left -= right;
                break;
            }
            case Op::Multiply: {
                AsterVec* leftVec = vecFrom(left, state);
                AsterVec* rightVec = vecFrom(right, state);
                if (leftVec || rightVec) {
                    if (leftVec && rightVec) return fail("Two vectors cannot multiply directly.");
                    const AsterVec v = leftVec ? *leftVec : *rightVec;
                    const float scale = leftVec ? right : left;
                    state.vectors.push_back({v.x * scale, v.y * scale, v.z * scale});
                    left = vecValue(static_cast<uint32_t>(state.vectors.size() - 1));
                    break;
                }
                left *= right;
                break;
            }
            case Op::Divide: {
                AsterVec* leftVec = vecFrom(left, state);
                if (leftVec) {
                    if (right == 0) return fail("Division by zero.");
                    const AsterVec v = *leftVec;
                    state.vectors.push_back({v.x / right, v.y / right, v.z / right});
                    left = vecValue(static_cast<uint32_t>(state.vectors.size() - 1));
                    break;
                }
                if (right == 0) return fail("Division by zero.");
                left /= right;
                break;
            }
            case Op::Equal:
            case Op::Unequal: {
                bool equal = false;
                uint32_t li = 0, ri = 0;
                if (instanceIndex(left, li) && instanceIndex(right, ri) && li < state.instances.size() &&
                    ri < state.instances.size() && isStructClass(program, state.instances[li].className)) {
                    const AsterInstance& a = state.instances[li];
                    const AsterInstance& b = state.instances[ri];
                    equal = a.className == b.className && a.fields == b.fields; // structs compare by value
                } else {
                    bool tagged = false;
                    if (taggedEqual(left, right, tagged)) equal = tagged;
                    else equal = left == right;
                }
                left = i.op == Op::Equal ? (equal ? 1.0f : 0.0f) : (equal ? 0.0f : 1.0f);
                break;
            }
            case Op::Greater: {
                int order = 0;
                left = stringCompare(state, left, right, order) ? (order > 0 ? 1.0f : 0.0f)
                                                                 : (left > right ? 1.0f : 0.0f);
                break;
            }
            case Op::Less: {
                int order = 0;
                left = stringCompare(state, left, right, order) ? (order < 0 ? 1.0f : 0.0f)
                                                                 : (left < right ? 1.0f : 0.0f);
                break;
            }
            case Op::GreaterEqual: {
                int order = 0;
                left = stringCompare(state, left, right, order) ? (order >= 0 ? 1.0f : 0.0f)
                                                                 : (left >= right ? 1.0f : 0.0f);
                break;
            }
            case Op::LessEqual: {
                int order = 0;
                left = stringCompare(state, left, right, order) ? (order <= 0 ? 1.0f : 0.0f)
                                                                 : (left <= right ? 1.0f : 0.0f);
                break;
            }
            default: return fail("Invalid arithmetic instruction.");
            }
            uint32_t tag = 0;
            if (!std::isfinite(left) && !instanceIndex(left, tag) && !stringIndex(left, tag) && !vecIndex(left, tag) &&
                !groupIndex(left, tag))
                return fail("Non-finite arithmetic result.");
        }
        }
    }
    return true;
    };
    while (!run()) {
        if (handlers.empty()) return false;
        const Handler handler = handlers.back();
        handlers.pop_back();
        stack.resize(handler.stackSize);
        const std::string message = output.empty() ? std::string("Error.") : output.back().message;
        // The error was handled: it does not reach the host's log.
        if (!output.empty()) output.pop_back();
        stack.push_back(makeString(state, message));
        pc = handler.target;
    }
    return true;
}

bool AsterScriptCompiler::accessPublic(const AsterProgram& program, AsterScriptState& state, const std::string& member,
                                       AsterMemberAccess access, float& value, float deltaTime,
                                       const AsterScriptBindings& bindings, AsterScriptExecution& execution,
                                       std::vector<AsterLogEntry>& output, std::string& error) {
    using Kind = AsterProgram::Member::Kind;
    if (access == AsterMemberAccess::Resolve && member.empty()) return true;
    for (const AsterExposedField& field : program.fields) {
        if (field.name != member) continue;
        if (!field.isPublic) {
            error = "Script member '" + member + "' is private (declare it 'expose public').";
            return false;
        }
        if (access == AsterMemberAccess::Resolve) return true;
        if (access == AsterMemberAccess::Call) {
            error = "'" + member + "' is not a function.";
            return false;
        }
        if (access == AsterMemberAccess::Read) {
            const auto found = state.variables.find(member);
            value = found == state.variables.end() ? field.defaultValue : found->second;
            return true;
        }
        if (!plainNumber(value)) {
            error = "'" + member + "' holds " + (field.type == AsterFieldType::Bool ? "true or false." : "a number.");
            return false;
        }
        state.variables[member] = field.type == AsterFieldType::Bool ? (value != 0.0f ? 1.0f : 0.0f) : value;
        return true;
    }
    const auto dot = member.find('.');
    const auto owner = program.members.find(member.substr(0, dot));
    const auto entry = program.members.find(member);
    if (entry == program.members.end() || owner == program.members.end()) {
        error = "Unknown script member '" + member + "'.";
        return false;
    }
    if (!entry->second.isPublic || !owner->second.isPublic) {
        error = "Script member '" + member + "' is private.";
        return false;
    }
    if (access == AsterMemberAccess::Resolve) return true;
    if (access == AsterMemberAccess::Call && entry->second.kind == Kind::Function) {
        if (execution.depth >= 32) {
            error = "Script function call depth limit exceeded.";
            return false;
        }
        value = 0.0f;
        ++execution.depth;
        const bool ok = runCode(program, entry->second.code, state, deltaTime, bindings, output, &execution, &value);
        --execution.depth;
        return ok;
    }
    if (access != AsterMemberAccess::Call && entry->second.kind == Kind::Variable) {
        if (access == AsterMemberAccess::Write && entry->second.constant) {
            error = "'" + member + "' is a constant and cannot be changed.";
            return false;
        }
        if (access == AsterMemberAccess::Write && entry->second.type == AsterValueType::Bool) {
            if (!plainNumber(value)) {
                error = kNotTruth;
                return false;
            }
            value = value != 0.0f ? 1.0f : 0.0f;
        }
        if (access == AsterMemberAccess::Write) state.variables[member] = value;
        else value = state.variables.at(member);
        return true;
    }
    error = "'" + member + (access == AsterMemberAccess::Call ? "' is not a function." : "' is not a variable.");
    return false;
}

bool AsterScriptCompiler::hasEntry(const AsterProgram& program) {
    const auto entry = program.members.find("entry");
    return entry != program.members.end() && entry->second.kind == AsterProgram::Member::Kind::Function;
}

bool AsterScriptCompiler::callEntry(const AsterProgram& program, AsterScriptState& state,
                                    const std::vector<std::string>& arguments,
                                    const AsterScriptBindings& bindings,
                                    std::vector<AsterLogEntry>& output, bool& found,
                                    std::string& error) {
    const auto entry = program.members.find("entry");
    found = entry != program.members.end() && entry->second.kind == AsterProgram::Member::Kind::Function;
    if (!found) return true;
    if (entry->second.params.size() > 1 ||
        (entry->second.params.size() == 1 && entry->second.paramTypes[0] != AsterValueType::Group)) {
        error = "entry takes no parameters or one group: entry() or entry(group args).";
        return false;
    }
    std::vector<float> parameters;
    if (entry->second.params.size() == 1) {
        std::vector<float> values;
        for (const std::string& argument : arguments) values.push_back(makeString(state, argument));
        state.groups.push_back(std::move(values));
        parameters.push_back(groupValue(static_cast<uint32_t>(state.groups.size() - 1)));
    }
    AsterScriptExecution execution;
    float result = 0.0f;
    return runCode(program, entry->second.code, state, 0.0f, bindings, output, &execution, &result,
                   &parameters);
}

bool AsterScriptCompiler::compileFile(const std::filesystem::path& path,
                                      std::vector<AsterLogEntry>& output,
                                      const AsterModuleRules& modules,
                                      const SliderSetter& setSlider,
                                      AsterScriptPhase phase,
                                      float deltaTime,
                                      std::unordered_map<std::string, float>* variables) {
    auto program = compile(path, output, modules);
    if (!program) return false;
    AsterScriptState state;
    if (variables) state.variables = *variables;
    initializeFields(*program, state);
    const bool ok = execute(*program, state, phase, deltaTime, setSlider, output);
    if (variables) *variables = std::move(state.variables);
    return ok;
}
