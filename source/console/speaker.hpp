// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/common.hpp"

#include <memory>

namespace yadt::console {

/// The console's speakers or headphones, for sounds at 48000 samples per second.
class Speaker {
public:
    /// How many samples of each side fit into one piece, and how many pieces can wait to be heard.
    static constexpr std::size_t Piece = 2048, Pieces = 4;
    Speaker(); ///< Throws an Error if the system does not let it.
    ~Speaker();
    /// Gives the next samples, for left and right in turn, up to `Piece` of each. False: no room yet.
    bool play(const std::int16_t* samples, std::size_t count);
    /// How many samples of each side are still to be heard, at most.
    std::size_t waiting();

private:
    struct Queue;
    std::unique_ptr<Queue> queue_;
};

} // namespace yadt::console
