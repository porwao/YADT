// SPDX-License-Identifier: GPL-3.0-or-later
//
// What kaiHEN lays over a game. How to tell it from the game's own files is known from NSD by Ben216k
// (https://github.com/Ben216k/NSD).
#pragma once

#include "node.hpp"

#include <set>

namespace yadt {

/// Modules ("subsdk3") that kaiHEN and its plugins add to the program files of every game.
struct AddedModules {
    std::set<std::string> names;
    /// Not empty when it cannot be told for sure which modules are the game's own: why.
    std::string doubt;
};
/// `card` is where the SD card is: "sdmc:".
AddedModules findAdded(const Nodes& exefs, const std::string& card);

/// Patches (IPS) on the SD card for modules of these program files.
std::vector<std::string> patchesFor(const Nodes& exefs, const std::string& card);

} // namespace yadt
