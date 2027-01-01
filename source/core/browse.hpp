// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "node.hpp"

#include <optional>

namespace yadt {

/// Folders first, each by name, for someone who looks for a file.
Nodes inOrder(Nodes nodes);

/// How many entries are shown at once. All that are more get into groups: some games have folders
/// with ten thousands of files, and a list of those would take minutes to scroll through.
constexpr std::size_t MostEntries = 200, GroupSize = 100;

/// Where the groups of `count` entries begin and end. Empty when all of them fit in one list. There
/// are never more than `GroupSize` groups, so a large group has groups in it again.
std::vector<std::pair<std::size_t, std::size_t>> groupsOf(std::size_t count);

/// The next or the previous file with the same ending as the one at `index`, such as ".bntx.zs".
std::optional<std::size_t> neighbour(const Nodes& nodes, std::size_t index, bool forward);

/// The folder on the SD card for something picked out of a dump: "Files/<game>/romfs/data", with
/// names that the card can hold. `path` begins with the game.
std::string folderForPicked(const std::vector<std::string>& path);

} // namespace yadt
