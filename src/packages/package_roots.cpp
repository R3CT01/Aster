#include "packages/package_roots.h"

#include "packages/semver.h"

#include <algorithm>
#include <cstdlib>

namespace {
std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}
} // namespace

namespace package_roots {
std::filesystem::path userPackages() {
#ifdef _WIN32
    if (const char* appData = std::getenv("APPDATA"); appData && *appData)
        return std::filesystem::u8path(appData) / "Aster" / "packages";
#else
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data)
        return std::filesystem::u8path(data) / "aster" / "packages";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::u8path(home) / ".local" / "share" / "aster" / "packages";
#endif
    return std::filesystem::current_path() / "Aster" / "packages";
}

std::filesystem::path userToolchains() {
#ifdef _WIN32
    if (const char* appData = std::getenv("APPDATA"); appData && *appData)
        return std::filesystem::u8path(appData) / "Aster" / "toolchains" / "aster";
#else
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data)
        return std::filesystem::u8path(data) / "aster" / "toolchains" / "aster";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::u8path(home) / ".local" / "share" / "aster" / "toolchains" / "aster";
#endif
    return std::filesystem::current_path() / "Aster" / "toolchains" / "aster";
}

std::filesystem::path projectPackages(const std::filesystem::path& projectDirectory) {
    return projectDirectory / "Packages";
}

std::vector<std::filesystem::path> installedToolchains(const std::filesystem::path& root) {
    struct Entry {
        SemVer version;
        std::filesystem::path path;
    };
    std::vector<Entry> found;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;
        SemVer version;
        if (!SemVer::parse(utf8(entry.path().filename()), version)) continue;
        found.push_back({version, entry.path()});
    }
    std::sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
        return a.version.compare(b.version) > 0; // highest first
    });
    std::vector<std::filesystem::path> paths;
    for (const Entry& entry : found) paths.push_back(entry.path);
    return paths;
}

std::filesystem::path resolveModule(const std::string& name,
                                   const std::vector<std::filesystem::path>& scriptRoots,
                                   const std::vector<std::filesystem::path>& packageRoots) {
    if (name.empty()) return {};
    std::error_code ec;
    // Script roots: the dotted name is a folder path (mygame/hud.ascript)
    std::filesystem::path relative;
    size_t start = 0;
    while (start <= name.size()) {
        size_t end = name.find('.', start);
        if (end == std::string::npos) end = name.size();
        if (end == start) return {};
        relative /= std::filesystem::u8path(name.substr(start, end - start));
        start = end + 1;
    }
    relative += ".ascript";
    for (const std::filesystem::path& root : scriptRoots) {
        const std::filesystem::path candidate = root / relative;
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    // Package roots: the whole name as a package, or the last segment as a script in one. Package names are
    // lowercase, so `include Input;` finds the package "input" where file names keep their case too.
    auto package = [](std::string text) {
        for (char& c : text)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return std::filesystem::u8path(text);
    };
    for (const std::filesystem::path& root : packageRoots) {
        const std::filesystem::path init = root / package(name) / "init.ascript";
        if (std::filesystem::is_regular_file(init, ec)) return init;
    }
    const size_t dot = name.find_last_of('.');
    const std::string prefix = dot == std::string::npos ? name : name.substr(0, dot);
    const std::string tail = dot == std::string::npos ? std::string() : name.substr(dot + 1);
    for (const std::filesystem::path& root : packageRoots) {
        const std::filesystem::path folder = root / package(prefix);
        const std::filesystem::path init = folder / "init.ascript";
        if (std::filesystem::is_regular_file(init, ec)) return init;
        if (!tail.empty()) {
            const std::filesystem::path script = folder / std::filesystem::u8path(tail + ".ascript");
            if (std::filesystem::is_regular_file(script, ec)) return script;
        }
    }
    return {};
}
} // namespace package_roots
