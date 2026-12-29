// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../console/games.hpp"

#include <borealis.hpp>

namespace yadt::ui {

/// The list of games. Picking one opens what can be done with it.
brls::View* gamesTab(const std::vector<console::Title>& titles);
/// All games as folders, each opened only when somebody looks into it.
NodePtr allGames(const std::vector<console::Title>& titles);

} // namespace yadt::ui
