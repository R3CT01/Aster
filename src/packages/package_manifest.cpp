#include "packages/package_manifest.h"

#include <sstream>

namespace {
bool nameValid(const std::string& name) {
    if (name.empty() || name.size() > 128) return false;
    for (const char c : name)
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '.' && c != '_' && c != '-') return false;
    return true;
}

// A quoted name: "mygame.hud"
bool quoted(const std::string& text, std::string& out) {
    std::istringstream stream(text);
    char quote = 0;
    if (!(stream >> std::ws >> quote) || quote != '"') return false;
    std::getline(stream, out, '"');
    return stream.good() || stream.eof();
}
} // namespace

bool PackageManifest::valid(std::string& error) const {
    if (!nameValid(name)) {
        error = "A package name is lowercase letters, digits, '.', '_' or '-' (up to 128).";
        return false;
    }
    if (version.text().empty()) {
        error = "The package has no version.";
        return false;
    }
    for (const PackageDependency& dependency : dependencies) {
        if (!nameValid(dependency.name)) {
            error = "Invalid dependency name '" + dependency.name + "'.";
            return false;
        }
        if (dependency.name == name) {
            error = "A package cannot depend on itself.";
            return false;
        }
    }
    return true;
}

bool PackageManifest::parse(const std::string& text, PackageManifest& out, std::string& error) {
    out = {};
    std::istringstream lines(text);
    std::string line;
    size_t number = 0;
    auto fail = [&](const std::string& why) {
        error = "package.aster line " + std::to_string(number) + ": " + why;
        return false;
    };
    while (std::getline(lines, line)) {
        ++number;
        const size_t comment = line.find('#');
        if (comment != std::string::npos) line.erase(comment);
        std::istringstream tokens(line);
        std::string keyword;
        if (!(tokens >> keyword)) continue;
        if (keyword == "package") {
            std::string rest;
            std::getline(tokens, rest);
            if (!quoted(rest, out.name)) return fail("Expected package \"name\".");
        } else if (keyword == "version") {
            std::string value;
            tokens >> value;
            if (!SemVer::parse(value, out.version)) return fail("Expected version 1.2.3.");
        } else if (keyword == "kind") {
            std::string value;
            tokens >> value;
            if (value == "library") out.kind = Kind::Library;
            else if (value == "toolchain") out.kind = Kind::Toolchain;
            else return fail("Expected kind library or toolchain.");
        } else if (keyword == "require") {
            std::string target, rangeText;
            tokens >> target;
            std::getline(tokens, rangeText);
            VersionRange range;
            if (!VersionRange::parse(rangeText, range)) return fail("Expected a version range after require " + target + ".");
            if (target == "aster") out.aster = range;
            else if (target == "engine") out.engine = range;
            else return fail("Expected require aster or require engine.");
        } else if (keyword == "depend") {
            std::string rest, dependencyName, rangeText;
            std::getline(tokens, rest);
            if (!quoted(rest, dependencyName)) return fail("Expected depend \"name\" range.");
            const size_t quote = rest.find('"', rest.find('"') + 1);
            if (quote != std::string::npos) rangeText = rest.substr(quote + 1);
            VersionRange range;
            if (!VersionRange::parse(rangeText, range)) return fail("Expected a version range after " + dependencyName + ".");
            out.dependencies.push_back({dependencyName, range});
        } else {
            return fail("Unknown keyword '" + keyword + "'.");
        }
    }
    return out.valid(error);
}

std::string PackageManifest::text() const {
    std::string result = "package \"" + name + "\"\nversion " + version.text() + "\nkind " +
                         (kind == Kind::Toolchain ? "toolchain" : "library") + "\n";
    if (aster) result += "require aster " + aster->text() + "\n";
    if (engine) result += "require engine " + engine->text() + "\n";
    for (const PackageDependency& dependency : dependencies)
        result += "depend \"" + dependency.name + "\" " + dependency.range.text() + "\n";
    return result;
}
