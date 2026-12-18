#pragma once

// Chooses one version of every package a set of requests needs, from a pool of available
// manifests (an installed folder today, a store of zips or a registry later). Highest versions
// are preferred; a choice that conflicts is undone and the next version tried
// (ASTER_LANGUAGE_PLAN.md, S4).

#include "packages/package_manifest.h"

#include <string>
#include <vector>

// On success `selection` holds one manifest per chosen package. On failure `error` names the
// requirement that could not be met.
bool resolvePackages(const std::vector<PackageManifest>& pool,
                     const std::vector<PackageDependency>& requests,
                     std::vector<PackageManifest>& selection, std::string& error);
