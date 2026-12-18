#pragma once

// Installs package zips into a root folder (a project's Packages folder or the user-level
// %APPDATA%/Aster/packages) and keeps packages.lock beside them (ASTER_LANGUAGE_PLAN.md, S4).

#include "packages/package_manifest.h"

#include <filesystem>
#include <string>
#include <vector>

class PackageManager {
public:
    struct Installed {
        PackageManifest manifest;
        std::filesystem::path folder;
    };

    explicit PackageManager(std::filesystem::path root);

    // Unpacks the zip into root/<name> (replacing another version) and rewrites the lock.
    // Dependencies come from packages already installed under the root.
    bool install(const std::filesystem::path& zip, std::string& error);
    // Every package under the root, by name.
    std::vector<Installed> installed(std::string& error) const;
    bool find(const std::string& name, Installed& out, std::string& error) const;
    // Every installed package's dependencies are satisfied under the root (the install check,
    // for the whole folder). `error` names the first conflict chain.
    bool consistent(std::string& error) const;
    bool writeLock(std::string& error) const;

    const std::filesystem::path& root() const { return root_; }
    std::filesystem::path lockPath() const { return root_ / "packages.lock"; }
    // Packs a package folder (with its package.aster) into an installable zip. An empty output
    // writes <folder>/../<name>-<version>.asterpkg; `written` gets the path used.
    bool build(const std::filesystem::path& folder, const std::filesystem::path& output,
               std::string& error, std::filesystem::path* written = nullptr) const;

private:
    // The installed version of a package (false if none).
    bool installedVersion(const std::string& name, SemVer& version) const;
    std::filesystem::path root_;
};
