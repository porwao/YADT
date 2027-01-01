// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a game's file is, and what somebody gets to see who opens it. Nothing is ever changed.
#pragma once

#include "output.hpp"
#include "texture.hpp"

namespace yadt {

struct Look {
    enum class Kind { Unknown, Folder, Textures, Picture, Sound };
    Kind kind = Kind::Unknown;
    NodePtr content;               ///< A folder; or the picture or sound (as WAV) as a file.
    std::vector<Texture> textures;
    /// What it is: "BWAV, ADPCM". Of an unknown one, why it cannot be shown, if there is more to say.
    std::string about;
};

/// Finds out by its content what a file is, and opens it. `above` has the folders that it is in, from the
/// top on: some games keep there what it takes to unpack their files. Throws an Error for a damaged one.
Look lookInto(const NodePtr& file, const Nodes& above, const Job& job);

/// Saves all textures of a file as PNG into a folder, one after the other, because that is how they fit into
/// memory. Those that cannot be read are in the job's problems. Returns how many are there.
u64 saveTextures(const std::vector<Texture>& textures, const std::string& folder, CopyOptions options, Job& job);

} // namespace yadt
