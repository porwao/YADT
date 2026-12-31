// SPDX-License-Identifier: GPL-3.0-or-later
//
// Finds the sounds in the files of a program, as the system's own apps have them.
#pragma once

#include "job.hpp"
#include "node.hpp"

namespace yadt {

struct FoundSounds {
    /// Every sound as a WAV with the name that it has there. Music that any player knows, and what YADT
    /// cannot read, is as it was. Sounds from different archives are in folders of their own.
    Nodes sounds;
    /// The files that they are from, unchanged, in their folders.
    Nodes originals;
    std::size_t count = 0;   ///< Of `sounds`.
    std::size_t unread = 0;  ///< Of these, those that are not in a format for every player.
    /// One line for each original: its path, its format and what was in it.
    std::vector<std::string> notes;
};
/// Looks through everything below `folder`. What cannot be read is told to the job.
FoundSounds findSounds(const NodePtr& folder, const Job& job, const std::function<void(const std::string&)>& problem);

} // namespace yadt
