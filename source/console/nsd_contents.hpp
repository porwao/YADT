// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/nsd_file.hpp"
#include "games.hpp"

namespace yadt::console {

/// Everything that goes into the NSD of a game. Throws an Error that says what to do when the game
/// cannot be saved whole, such as with an update while YADT does not run in the place of the game.
NsdGame nsdOf(const Title& title, const Choice& choice, Job& job);

/// How many processor cores YADT may use.
int cores();

} // namespace yadt::console
