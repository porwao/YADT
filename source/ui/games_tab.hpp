// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../console/games.hpp"

#include <borealis.hpp>

namespace yadt::ui {

/// The list of games. Picking one opens what can be done with it.
brls::View* gamesTab(const std::vector<console::Title>& titles);
/// All games as folders, each opened only when somebody looks into it.
NodePtr allGames(const std::vector<console::Title>& titles);
/// The name of its folder there: with the update, or with the parts of it that can be read now.
std::string gameName(const console::Title& title);
/// One game decrypted, as folders. What is missing is in the job's problems.
NodePtr gameFolder(const console::Title& title, const console::Choice& choice, Job& job);
/// The installed update as an NSP, from the console's own system.
NodePtr encryptedUpdate(const console::Title& title);

} // namespace yadt::ui
