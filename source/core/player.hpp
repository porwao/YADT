// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "node.hpp"

#include <algorithm>

namespace yadt {

/// Makes what speakers take out of a WAV: 48000 samples per second for each of two sides.
class Player {
public:
    static constexpr u32 Rate = 48000;
    /// Throws an Error if it is not a WAV with plain samples of 16 bits, which is what YADT makes.
    explicit Player(const NodePtr& wav);

    u32 rate() const { return rate_; }
    u32 channels() const { return channels_; }
    double length() const { return static_cast<double>(frames_) / rate_; } ///< In seconds.
    double position() const { return std::min(next_, static_cast<double>(frames_)) / rate_; }
    void moveTo(double seconds);

    /// The next `count` samples for the left and the right side in turn. Returns how many there were.
    std::size_t read(std::int16_t* out, std::size_t count);

private:
    /// Both sides at a place in the file; nothing outside of it.
    void at(s64 frame, double (&sides)[2]);

    ReaderPtr reader_;
    u64 start_ = 0, frames_ = 0;
    u32 rate_ = 0, channels_ = 0;
    double next_ = 0; ///< Where it is, in samples of the file.
    /// The samples around that place. Read strictly one after the other: going back in a compressed sound
    /// means to unpack it from its beginning again.
    Bytes near_;
    u64 nearStart_ = 0, nearCount_ = 0;
};

} // namespace yadt
