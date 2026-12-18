#include "packages/semver.h"

#include <charconv>
#include <sstream>

namespace {
bool number(const std::string& text, size_t& at, int& out) {
    const char* begin = text.data() + at;
    const auto parsed = std::from_chars(begin, text.data() + text.size(), out);
    if (parsed.ec != std::errc{} || parsed.ptr == begin || out < 0) return false;
    at = static_cast<size_t>(parsed.ptr - text.data());
    return true;
}
} // namespace

bool SemVer::parse(const std::string& text, SemVer& out) {
    out = {};
    size_t at = 0;
    if (!number(text, at, out.major)) return false;
    if (at < text.size() && text[at] == '.') {
        ++at;
        if (!number(text, at, out.minor)) return false;
        if (at < text.size() && text[at] == '.') {
            ++at;
            if (!number(text, at, out.patch)) return false;
        }
    }
    return at == text.size();
}

int SemVer::compare(const SemVer& other) const {
    if (major != other.major) return major < other.major ? -1 : 1;
    if (minor != other.minor) return minor < other.minor ? -1 : 1;
    if (patch != other.patch) return patch < other.patch ? -1 : 1;
    return 0;
}

std::string SemVer::text() const {
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

bool VersionRange::parse(const std::string& text, VersionRange& out) {
    out = {};
    std::istringstream tokens(text);
    std::string token;
    bool any = false; // something was accepted ("*" or a bound)
    while (tokens >> token) {
        if (token == "*") {
            if (out.bounds.size()) return false;
            any = true;
            continue;
        }
        Bound bound;
        std::string rest = token;
        char mode = 0;
        if (rest.starts_with(">=")) { mode = 'g'; rest.erase(0, 2); }
        else if (rest.starts_with("<=")) { mode = 'l'; rest.erase(0, 2); }
        else if (rest.starts_with("==")) { mode = 'e'; rest.erase(0, 2); }
        else if (rest.starts_with(">")) { mode = 'g'; rest.erase(0, 1); }
        else if (rest.starts_with("<")) { mode = 'l'; rest.erase(0, 1); }
        else if (rest.starts_with("=")) { mode = 'e'; rest.erase(0, 1); }
        else if (rest.starts_with("^")) { mode = 'c'; rest.erase(0, 1); }
        else if (rest.starts_with("~")) { mode = 't'; rest.erase(0, 1); }
        else { mode = 'e'; }
        if (!SemVer::parse(rest, bound.version)) return false;
        if (mode == 'c' || mode == 't') {
            // The minimum first, then the next major (caret) or minor (tilde)
            out.bounds.push_back({Bound::Op::AtLeast, bound.version});
            Bound upper;
            upper.op = Bound::Op::Below;
            upper.version = bound.version;
            if (mode == 't' || bound.version.major == 0) {
                upper.version.minor += 1;
                upper.version.patch = 0;
            } else {
                upper.version.major += 1;
                upper.version.minor = upper.version.patch = 0;
            }
            out.bounds.push_back(upper);
            any = true;
            continue;
        }
        bound.op = mode == 'g' ? Bound::Op::AtLeast : mode == 'l' ? Bound::Op::Below : Bound::Op::Exactly;
        out.bounds.push_back(bound);
        any = true;
    }
    return any || text.find_first_not_of(" \t") == std::string::npos;
}

bool VersionRange::contains(const SemVer& version) const {
    for (const Bound& bound : bounds) {
        const int order = version.compare(bound.version);
        if (bound.op == Bound::Op::AtLeast && order < 0) return false;
        if (bound.op == Bound::Op::Below && order >= 0) return false;
        if (bound.op == Bound::Op::Exactly && order != 0) return false;
    }
    return true;
}

std::string VersionRange::text() const {
    std::string result;
    for (const Bound& bound : bounds) {
        if (!result.empty()) result += ' ';
        result += bound.op == Bound::Op::AtLeast ? ">=" : bound.op == Bound::Op::Below ? "<" : "==";
        result += bound.version.text();
    }
    return result;
}
