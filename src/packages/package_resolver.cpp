#include "packages/package_resolver.h"

#include <algorithm>

namespace {
struct Need {
    PackageDependency dependency;
    std::string requirer; // "" = the project asked for it
};

// Backtracking over the needs: pick the highest version that fits, undo the choice when a
// later need conflicts, and try the next version.
bool solve(const std::vector<PackageManifest>& pool, std::vector<PackageManifest>& chosen,
           std::vector<Need> pending, std::string& error) {
    while (!pending.empty()) {
        const Need need = pending.back();
        pending.pop_back();
        const auto selected = std::find_if(chosen.begin(), chosen.end(),
            [&](const PackageManifest& value) { return value.name == need.dependency.name; });
        if (selected != chosen.end()) {
            if (need.dependency.range.contains(selected->version)) continue;
            error = (need.requirer.empty() ? std::string("The project")
                                           : "\"" + need.requirer + "\"") +
                    " needs \"" + need.dependency.name + "\" " + need.dependency.range.text() +
                    ", but " + selected->version.text() + " was chosen.";
            return false;
        }
        std::vector<const PackageManifest*> candidates;
        for (const PackageManifest& manifest : pool)
            if (manifest.name == need.dependency.name && need.dependency.range.contains(manifest.version))
                candidates.push_back(&manifest);
        if (candidates.empty()) {
            error = (need.requirer.empty() ? std::string("The project")
                                           : "\"" + need.requirer + "\"") +
                    " needs \"" + need.dependency.name + "\" " + need.dependency.range.text() +
                    ", which is not available.";
            return false;
        }
        std::sort(candidates.begin(), candidates.end(), [](const PackageManifest* a, const PackageManifest* b) {
            return a->version.compare(b->version) > 0; // highest first
        });
        std::string why;
        for (const PackageManifest* candidate : candidates) {
            chosen.push_back(*candidate);
            std::vector<Need> next = pending;
            for (const PackageDependency& dependency : candidate->dependencies)
                next.push_back({dependency, candidate->name});
            if (solve(pool, chosen, next, why)) return true;
            if (error.empty()) error = why;
            chosen.pop_back();
        }
        return false;
    }
    return true;
}
} // namespace

bool resolvePackages(const std::vector<PackageManifest>& pool, const std::vector<PackageDependency>& requests,
                     std::vector<PackageManifest>& selection, std::string& error) {
    selection.clear();
    error.clear();
    std::vector<Need> pending;
    for (const PackageDependency& request : requests) pending.push_back({request, {}});
    if (!solve(pool, selection, std::move(pending), error)) {
        selection.clear();
        return false;
    }
    std::sort(selection.begin(), selection.end(), [](const PackageManifest& a, const PackageManifest& b) {
        return a.name < b.name;
    });
    return true;
}
