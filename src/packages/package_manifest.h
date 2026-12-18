#pragma once

// A package manifest (`package.aster`), the description inside every installable zip
// (ASTER_LANGUAGE_PLAN.md, S4).

#include "packages/semver.h"

#include <optional>
#include <string>
#include <vector>

struct PackageDependency {
    std::string name;
    VersionRange range;
};

struct PackageManifest {
    enum class Kind { Library, Toolchain };
    std::string name;
    SemVer version;
    Kind kind = Kind::Library;
    std::optional<VersionRange> aster;  // the language version it needs
    std::optional<VersionRange> engine; // the AsterScript module surface it needs
    std::vector<PackageDependency> dependencies;

    // Parses the text form; on failure `error` says which line and why.
    static bool parse(const std::string& text, PackageManifest& out, std::string& error);
    std::string text() const; // the same form, for writing
    bool valid(std::string& error) const;
};
