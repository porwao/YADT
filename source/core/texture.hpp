// SPDX-License-Identifier: GPL-3.0-or-later
//
// The textures of Nintendo's games, as they are in BNTX files.
#pragma once

#include "job.hpp"
#include "node.hpp"
#include "picture.hpp"

namespace yadt {

struct Texture {
    std::string name;
    NodePtr file;              ///< That it is in,
    u64 start = 0, size = 0;   ///< and where: all layers, each with its smaller sizes after it.
    u32 width = 0, height = 0;
    u32 depth = 1;             ///< Of 3D textures.
    u32 layers = 1;            ///< Six for a cube.
    u32 format = 0;            ///< The number in the file.
    u8 channels[4] = { 2, 3, 4, 5 }; ///< Where red, green, blue and alpha come from: 0 and 1 are themselves, 2 to 5 the four of the format.
    u32 blockHeight = 0;       ///< As a power of two, in groups of eight lines.
    bool inOrder = false;      ///< Line after line, which the console only uses for special cases.
    bool switch2 = false;      ///< Else it is for the graphics chip of Switch 1.

    /// How many pictures it has: layers, or slices of a 3D texture.
    u32 pictures() const { return depth > 1 ? depth : layers; }
};

/// "BC7"; the number if YADT does not know it.
std::string formatName(u32 format);
/// "1024 x 1024, BC7, 6 layers"
std::string describe(const Texture& texture);

/// Whether a BNTX begins with this.
bool isBntx(const Bytes& start);
/// The textures of the BNTX that begins at `at`. Throws an Error if there is none or a damaged one. If
/// given, `end` gets where it ends.
std::vector<Texture> readBntx(const NodePtr& file, u64 at = 0, u64* end = nullptr);
/// The textures of every BNTX anywhere in a file. Models, fonts and effects have theirs in them.
std::vector<Texture> findTextures(const NodePtr& file, const Job& job);

/// One picture of a texture in full size. Throws an Error, also for a format that YADT does not know.
Picture pictureOf(const Texture& texture, u32 index, const Job& job);
/// The same as a PNG; a folder of them if there are several.
NodePtr pngOf(const Texture& texture, const Job& job);

} // namespace yadt
