#pragma once

// Where packages and toolchains live (ASTER_LANGUAGE_PLAN.md, S4):
//   <project>/Packages/                        a project's libraries (one version each)
//   <project>/packages.lock                    ... and what it resolved to
//   %APPDATA%/Aster/packages/                   the user-level libraries
//   %APPDATA%/Aster/toolchains/aster/<version>/ several language versions side by side

#include <filesystem>
#include <string>
#include <vector>

namespace package_roots {
// The per-user library root (created on install, not here).
std::filesystem::path userPackages();
// The per-user toolchain root: its <version> folders hold a language library each.
std::filesystem::path userToolchains();
// A project's library root.
std::filesystem::path projectPackages(const std::filesystem::path& projectDirectory);

// The version folders under a toolchain root, highest version first. A folder whose name is not
// a version is ignored.
std::vector<std::filesystem::path> installedToolchains(const std::filesystem::path& root);

// A dotted module name ("mygame.hud", or "mygame.hud.helpers") to a source file, trying script
// roots first (mygame/hud.ascript) and then package roots (mygame.hud/init.ascript, then
// mygame.hud/helpers.ascript). Empty when nothing matches.
std::filesystem::path resolveModule(const std::string& name,
                                   const std::vector<std::filesystem::path>& scriptRoots,
                                   const std::vector<std::filesystem::path>& packageRoots);
} // namespace package_roots
