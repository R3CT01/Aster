#pragma once

// The command line's host surface: the engine's AsterScript modules as generic stubs, so scripts
// written for Aster Engine still compile outside it. The engine's real surface (with its property
// rules) is part of the engine; until AsterScript is installable as a package, this mirrors only
// what the command line needs to run and check those scripts.

#include "script/aster_script.h"

#include <algorithm>
#include <iterator>
#include <string>

inline AsterModuleRules commandLineModuleRules() {
    AsterModuleRules rules;
    rules.names = {"environment", "weather", "sun", "wind", "clouds", "fog", "snow",
                   "terrain", "Camera", "Animation", "Physics", "Ui", "Cinematic", "Player", "Keyboard"};
    // What the input package asks the host. Here no key is ever down.
    rules.functions = {{"Keyboard", "held", 1, 1}, {"Keyboard", "pressed", 1, 1}, {"Keyboard", "released", 1, 1},
                       {"Keyboard", "bind", 2, 2}, {"Keyboard", "name", 1, 1}};
    rules.clipSlots = {"idle", "walk", "run", "turnLeft", "turnRight", "turnLeft180",
                       "turnRight180", "runPivotLeft", "runPivotRight", "runStop",
                       "strafeLeft", "strafeRight"};
    rules.pathModules = {"Ui"};
    // The two properties the language's grammar treats specially: a scene object
    // (`Camera.target = player;`) and a Player Locomotion clip slot (`Animation.walk = walkClip;`).
    rules.namedProperty = [](const std::string& module, const std::string& property, int& kind,
                             std::string&) {
        if (module == "Camera" && property == "target") {
            kind = 1; // an exposed object field (or an expression holding an id)
            return true;
        }
        if (module == "Animation") {
            constexpr const char* slots[] = {"idle", "walk", "run", "turnLeft", "turnRight",
                                             "turnLeft180", "turnRight180", "runPivotLeft",
                                             "runPivotRight", "runStop", "strafeLeft", "strafeRight"};
            if (std::find(std::begin(slots), std::end(slots), property) != std::end(slots)) {
                kind = 2; // a Player Locomotion clip slot
                return true;
            }
        }
        return false;
    };
    // Every other module property is accepted (the engine's AsterScript validates them).
    return rules;
}
