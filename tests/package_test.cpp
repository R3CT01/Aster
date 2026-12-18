// The package manager (packages/): versions and ranges, manifests, zip reading and installing.
#include "packages/package_manager.h"
#include "packages/package_manifest.h"
#include "packages/package_resolver.h"
#include "packages/package_roots.h"
#include "packages/semver.h"
#include "packages/zip_archive.h"

#include <libdeflate.h>

#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static void put16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(value & 0xFF);
    out.push_back(value >> 8);
}
static void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back((value >> (8 * i)) & 0xFF);
}

// A zip in memory (stored or deflated entries) - the installer is the writer's counterpart.
static std::vector<uint8_t> makeZip(const std::vector<std::pair<std::string, std::string>>& files, bool compress) {
    struct Entry {
        std::string name;
        uint16_t method = 0;
        uint32_t crc = 0, compressed = 0, uncompressed = 0, offset = 0;
    };
    std::vector<uint8_t> out;
    std::vector<Entry> entries;
    libdeflate_compressor* compressor = compress ? libdeflate_alloc_compressor(6) : nullptr;
    for (const auto& [name, content] : files) {
        Entry entry;
        entry.name = name;
        entry.crc = libdeflate_crc32(0, reinterpret_cast<const uint8_t*>(content.data()), content.size());
        entry.uncompressed = static_cast<uint32_t>(content.size());
        entry.offset = static_cast<uint32_t>(out.size());
        std::vector<uint8_t> payload(content.begin(), content.end());
        if (compressor) {
            payload.resize(libdeflate_deflate_compress_bound(compressor, content.size()));
            const size_t written = libdeflate_deflate_compress(compressor, content.data(), content.size(),
                                                              payload.data(), payload.size());
            check(written > 0, "zip compression failed");
            payload.resize(written);
            entry.method = 8;
        }
        entry.compressed = static_cast<uint32_t>(payload.size());
        put32(out, 0x04034b50u); put16(out, 20); put16(out, 0); put16(out, entry.method);
        put16(out, 0); put16(out, 0); put32(out, entry.crc); put32(out, entry.compressed); put32(out, entry.uncompressed);
        put16(out, static_cast<uint16_t>(name.size())); put16(out, 0);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), payload.begin(), payload.end());
        entries.push_back(entry);
    }
    if (compressor) libdeflate_free_compressor(compressor);
    const uint32_t directoryOffset = static_cast<uint32_t>(out.size());
    for (const Entry& entry : entries) {
        put32(out, 0x02014b50u); put16(out, 20); put16(out, 20); put16(out, 0); put16(out, entry.method);
        put16(out, 0); put16(out, 0); put32(out, entry.crc); put32(out, entry.compressed); put32(out, entry.uncompressed);
        put16(out, static_cast<uint16_t>(entry.name.size())); put16(out, 0); put16(out, 0);
        put16(out, 0); put16(out, 0); put32(out, 0); put32(out, entry.offset);
        out.insert(out.end(), entry.name.begin(), entry.name.end());
    }
    const uint32_t directorySize = static_cast<uint32_t>(out.size()) - directoryOffset;
    put32(out, 0x06054b50u); put16(out, 0); put16(out, 0);
    put16(out, static_cast<uint16_t>(entries.size())); put16(out, static_cast<uint16_t>(entries.size()));
    put32(out, directorySize); put32(out, directoryOffset); put16(out, 0);
    return out;
}

static void writeFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    check(bool(out), "Could not write a test file");
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

int main(int argc, char** argv) try {
    check(argc == 2, "Expected a scratch folder path.");
    const std::filesystem::path scratch = std::filesystem::u8path(argv[1]);
    std::error_code ec;
    std::filesystem::remove_all(scratch, ec);
    std::filesystem::create_directories(scratch, ec);

    // ---- Versions and ranges
    SemVer a, b;
    check(SemVer::parse("1.2.3", a) && a.major == 1 && a.minor == 2 && a.patch == 3, "semver parse");
    check(SemVer::parse("2", b) && b.text() == "2.0.0", "semver partial parse");
    check(a.compare(b) < 0 && b.compare(a) > 0 && a.compare(a) == 0, "semver order");
    check(!SemVer::parse("1.2.x", b) && !SemVer::parse("", b), "semver rejects");
    VersionRange range;
    check(VersionRange::parse(">=1.0 <2.0", range) && range.contains({1, 5, 0}) && !range.contains({2, 0, 0}) &&
          !range.contains({0, 9, 9}), "range bounds");
    check(VersionRange::parse("^1.2.0", range), "caret parse");
    check(range.contains({1, 9, 0}), "caret contains");
    check(!range.contains({2, 0, 0}), "caret upper bound");
    check(VersionRange::parse("~1.2.0", range) && range.contains({1, 2, 9}) && !range.contains({1, 3, 0}), "tilde range");
    check(VersionRange::parse("1.2.3", range) && range.contains({1, 2, 3}) && !range.contains({1, 2, 4}), "exact range");
    check(VersionRange::parse("*", range), "any range parse");
    check(range.contains({9, 9, 9}), "any range contains");
    check(!VersionRange::parse("1.x", range), "any range rejects");

    // ---- Manifest
    const std::string manifestText =
        "package \"mygame.hud\"\nversion 1.2.0\nkind library\nrequire aster >=0.9 <1.0\n"
        "require engine >=0.8\ndepend \"mygame.core\" >=1.0 <2.0\n";
    PackageManifest manifest;
    std::string error;
    check(PackageManifest::parse(manifestText, manifest, error), error.c_str());
    check(manifest.name == "mygame.hud" && manifest.version.text() == "1.2.0" && manifest.aster.has_value() &&
          manifest.engine.has_value() && manifest.dependencies.size() == 1 &&
          manifest.dependencies[0].name == "mygame.core", "manifest fields");
    PackageManifest roundTrip;
    check(PackageManifest::parse(manifest.text(), roundTrip, error) && roundTrip.name == manifest.name &&
          roundTrip.dependencies.size() == 1, "manifest round trip");
    check(!PackageManifest::parse("package \"Bad Name\"\nversion 1.0.0\n", manifest, error), "bad package name accepted");
    check(!PackageManifest::parse("package \"ok\"\nversion nope\n", manifest, error), "bad version accepted");
    check(!PackageManifest::parse("package \"ok\"\nversion 1.0.0\nfrobnicate 3\n", manifest, error), "unknown keyword accepted");

    // ---- Zip reading
    const std::vector<std::pair<std::string, std::string>> files = {
        {"package.aster", manifestText}, {"hud.ascript", "float x = 1;"}};
    for (const bool compress : {false, true}) {
        ZipArchive archive;
        check(archive.open(makeZip(files, compress), error), error.c_str());
        check(archive.entries().size() == 2 && archive.contains("hud.ascript"), "zip entries");
        std::string text;
        check(archive.readText("hud.ascript", text, error) && text == "float x = 1;", "zip read");
    }
    {
        ZipArchive archive;
        check(!archive.open(makeZip({{"../evil.txt", "boo"}}, true), error) &&
              error.find("escapes") != std::string::npos, "a traversal entry was accepted");
    }

    // ---- Installing
    PackageManager manager(scratch / "Packages");
    const auto coreZip = scratch / "core-1.0.0.zip";
    const auto coreZip2 = scratch / "core-2.0.0.zip";
    const auto hudZip = scratch / "hud-1.2.0.zip";
    const auto evilZip = scratch / "evil.zip";
    writeFile(coreZip, makeZip({{"package.aster", "package \"demo.core\"\nversion 1.0.0\nkind library\n"},
                                {"core.ascript", "float value = 1;"}}, true));
    writeFile(coreZip2, makeZip({{"package.aster", "package \"demo.core\"\nversion 2.0.0\nkind library\n"}}, true));
    writeFile(hudZip, makeZip({{"package.aster", "package \"demo.hud\"\nversion 1.0.0\ndepend \"demo.core\" >=1.0 <2.0\n"},
                               {"hud.ascript", "float shown = 1;"}}, true));
    writeFile(evilZip, makeZip({{"package.aster", "package \"demo.evil\"\nversion 1.0.0\n"},
                                {"../evil.txt", "boo"}}, false));
    check(!manager.install(hudZip, error) && error.find("not installed") != std::string::npos,
          "a package installed without its dependency");
    check(manager.install(coreZip, error), error.c_str());
    check(std::filesystem::exists(scratch / "Packages" / "demo.core" / "core.ascript"), "package files");
    check(manager.install(hudZip, error), error.c_str());
    {
        std::ifstream lock(manager.lockPath(), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(lock), std::istreambuf_iterator<char>()};
        check(text.find("package \"demo.core\" 1.0.0") != std::string::npos &&
              text.find("package \"demo.hud\" 1.0.0") != std::string::npos, "lock file");
    }
    check(manager.install(coreZip2, error), error.c_str());
    check(!manager.install(hudZip, error) && error.find("2.0.0 is installed") != std::string::npos,
          "a dependency outside the range was accepted");
    check(manager.install(coreZip, error), error.c_str()); // back to 1.0.0
    check(manager.install(hudZip, error), error.c_str());
    check(!manager.install(evilZip, error) && error.find("escapes") != std::string::npos,
          "an unsafe zip installed");
    // ---- Version resolution from a pool
    {
        auto package = [](const char* name, const char* version) {
            PackageManifest manifest;
            std::string why;
            check(PackageManifest::parse(std::string("package \"") + name + "\"\nversion " + version + "\n",
                                         manifest, why), why.c_str());
            return manifest;
        };
        std::vector<PackageManifest> pool = {package("demo.core", "1.0.0"), package("demo.core", "2.0.0"),
                                             package("demo.hud", "1.0.0"), package("demo.hud", "2.0.0")};
        VersionRange below;
        check(VersionRange::parse(">=1 <2", below), "range");
        VersionRange fromTwo;
        check(VersionRange::parse(">=2", fromTwo), "range");
        pool[2].dependencies.push_back({"demo.core", below});  // hud 1.0 needs core 1.x
        pool[3].dependencies.push_back({"demo.core", fromTwo}); // hud 2.0 needs core 2.x
        std::vector<PackageManifest> selection;
        std::string why;
        check(resolvePackages(pool, {{"demo.hud", {}}}, selection, why), why.c_str());
        check(selection.size() == 2 && selection[0].name == "demo.core" && selection[0].version.text() == "2.0.0" &&
              selection[1].name == "demo.hud" && selection[1].version.text() == "2.0.0",
              "the resolver did not pick the highest versions");
        VersionRange exact;
        check(VersionRange::parse("1.0.0", exact), "exact range");
        check(resolvePackages(pool, {{"demo.hud", exact}}, selection, why) &&
              selection[0].version.text() == "1.0.0" && selection[1].version.text() == "1.0.0",
              "the resolver did not backtrack to a compatible core");
        pool[2].dependencies.push_back({"demo.gone", {}}); // nothing provides it
        check(!resolvePackages(pool, {{"demo.hud", exact}}, selection, why) &&
              why.find("demo.gone") != std::string::npos, "the resolver accepted a missing dependency");
    }
    {
        PackageManager::Installed found;
        check(manager.find("demo.hud", found, error) && found.manifest.version.text() == "1.0.0", "installed lookup");
        check(manager.installed(error).size() == 2, "installed list");
    }

    // ---- Install roots and versioned toolchain folders
    check(!package_roots::userPackages().empty(), "the user package root is empty");
    check(package_roots::projectPackages(scratch) == scratch / "Packages", "the project package root");
    {
        const auto toolchains = scratch / "toolchains";
        std::filesystem::create_directories(toolchains / "1.0.0", ec);
        std::filesystem::create_directories(toolchains / "2.1.0", ec);
        std::filesystem::create_directories(toolchains / "not-a-version", ec);
        const auto versions = package_roots::installedToolchains(toolchains);
        check(versions.size() == 2 && versions[0].filename() == "2.1.0" && versions[1].filename() == "1.0.0",
              "toolchain versions are not highest first");
    }

    // ---- Toolchain packages install side by side by version (the loader's layout)
    {
        PackageManager toolchains(scratch / "toolchain-install");
        const auto zip = scratch / "aster-0.1.0.zip";
        writeFile(zip, makeZip({{"package.aster", "package \"aster\"\nversion 0.1.0\nkind toolchain\n"},
                                 {"aster.dll", "not really a library"}}, true));
        check(toolchains.install(zip, error), error.c_str());
        check(std::filesystem::exists(scratch / "toolchain-install" / "0.1.0" / "aster.dll"),
              "a toolchain did not install into its version folder");
        check(!std::filesystem::exists(toolchains.lockPath()), "a toolchain wrote a lockfile");
        const auto versions = package_roots::installedToolchains(scratch / "toolchain-install");
        check(versions.size() == 1 && versions[0].filename() == "0.1.0", "the installed toolchain is not found");
    }

    // ---- Consistency across the whole root
    check(manager.consistent(error), error.c_str());
    {
        std::filesystem::create_directories(scratch / "Packages" / "demo.broken", ec);
        std::ofstream broken(scratch / "Packages" / "demo.broken" / "package.aster", std::ios::binary);
        broken << "package \"demo.broken\"\nversion 1.0.0\ndepend \"demo.core\" >=5.0\n";
    }
    check(!manager.consistent(error) && error.find("demo.broken") != std::string::npos &&
          error.find(">=5.0.0") != std::string::npos, "an inconsistent package set was accepted");
    std::filesystem::remove_all(scratch / "Packages" / "demo.broken", ec);
    check(manager.consistent(error), error.c_str());

    // ---- Building a package folder into an installable zip
    {
        const auto source = scratch / "demo.source";
        std::filesystem::create_directories(source / "sub", ec);
        {
            std::ofstream manifestFile(source / "package.aster", std::ios::binary);
            manifestFile << "package \"demo.built\"\nversion 1.2.3\n";
        }
        {
            std::ofstream thing(source / "sub" / "thing.ascript", std::ios::binary);
            thing << "float x = 1;";
        }
        const auto built = scratch / "demo.built.asterpkg";
        std::filesystem::path written;
        check(manager.build(source, built, error, &written), error.c_str());
        check(written == built && std::filesystem::exists(built), "the package zip was not written");
        PackageManager target(scratch / "Built");
        check(target.install(built, error), error.c_str());
        std::ifstream thing(scratch / "Built" / "demo.built" / "sub" / "thing.ascript", std::ios::binary);
        const std::string content{std::istreambuf_iterator<char>(thing), std::istreambuf_iterator<char>()};
        check(content == "float x = 1;", "the built package's files did not survive");
    }
    std::filesystem::remove_all(scratch, ec);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
