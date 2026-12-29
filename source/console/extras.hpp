// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "games.hpp"

namespace yadt::console {

/// One thing in the list of extras. `open` can take a moment and throw an Error.
struct Extra {
    std::string name, description;
    std::function<NodePtr(Job&)> open;
    std::string warning; ///< Asked before it is dumped; empty: none.
    /// About how large it is, where opening it to find out would take long or change something.
    /// Throws an Error if there is nothing to dump.
    std::function<u64(const Job&)> size;
    bool last = false;   ///< Whether games may be unreadable after it.
};
/// Everything besides games, firmware and NAND that can be saved. All of it is only read.
std::vector<Extra> listExtras();

/// The firmware's data and programs decrypted, by title ID.
NodePtr systemDataFolder();
NodePtr systemProgramsFolder();
/// The save data of one game, for each user. Null when there is none.
NodePtr savesOf(u64 application, const std::string& name);

} // namespace yadt::console
