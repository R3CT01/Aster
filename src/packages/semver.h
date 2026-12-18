#pragma once

// Semantic versions and the version ranges a package manifest uses
// (ASTER_LANGUAGE_PLAN.md, S4). No dependencies beyond the standard library.

#include <string>
#include <vector>

struct SemVer {
    int major = 0, minor = 0, patch = 0;

    // "1.2.3" (a missing part is 0: "1" is 1.0.0)
    static bool parse(const std::string& text, SemVer& out);
    int compare(const SemVer& other) const;
    std::string text() const;
    bool operator==(const SemVer&) const = default;
};

// "*" (anything), "1.2.3" (exactly), ">=1.0 <2.0", ">1.0.0", "<=2.0.0", "^1.2.0" (>=1.2.0 <2.0.0),
// "~1.2.0" (>=1.2.0 <1.3.0). Several tokens combine (all must hold).
struct VersionRange {
    struct Bound {
        enum class Op { AtLeast, Below, Exactly } op = Op::AtLeast;
        SemVer version;
    };
    std::vector<Bound> bounds; // empty = any version

    static bool parse(const std::string& text, VersionRange& out);
    bool contains(const SemVer& version) const;
    std::string text() const; // "" for any version
};
