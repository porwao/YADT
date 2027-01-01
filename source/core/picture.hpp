// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

namespace yadt {

struct Picture {
    u32 width = 0, height = 0;
    Bytes pixels; ///< Red, green, blue and alpha of each, from the top left, one byte each.
};

/// Larger ones are not opened: no game has them, and the console might run out of memory.
constexpr u32 LargestSide = 16384;
constexpr u64 MostPixels = 8192 * 8192;

/// Whether a file with this start is a picture that readPicture() knows: PNG, JPEG, BMP or GIF.
bool isPicture(const Bytes& start);
/// Throws an Error if it is damaged or too large.
Picture readPicture(const Bytes& file);
/// Packs a picture as PNG.
Bytes pngOf(const Picture& picture);

} // namespace yadt
