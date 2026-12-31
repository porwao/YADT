// SPDX-License-Identifier: GPL-3.0-or-later
//
// Single sounds in Nintendo's formats, and how they become WAV files.
#pragma once

#include "node.hpp"

namespace yadt {

/// Where the samples of a sound lie in a file, and how they are stored.
struct Wave {
    enum class Codec { Pcm8, Pcm16, Adpcm, Unknown };
    struct Channel {
        u64 start = 0;
        std::int16_t factors[16] = {}; ///< Of the ADPCM, as are the two samples before the first.
        std::int16_t before[2] = {};
    };
    std::string format; ///< "BFWAV", "BWAV" or "BFSTM".
    Codec codec = Codec::Unknown;
    u32 codecNumber = 0;
    u32 rate = 0, samples = 0, loopStart = 0, loopEnd = 0;
    bool loops = false;
    bool beginning = false;    ///< The rest is in a file of its own.
    std::vector<Channel> channels;
    u64 block = 0, lastBlock = 0; ///< Bytes of one channel before those of the next; 0: all of them.
    u64 end = 0;               ///< Behind its last byte in the file; 0: unknown.
};

/// Reads the sound that begins at `at`. `start` has the first bytes of a file with `fileSize`. Returns
/// false when there is none, or a damaged one.
bool readWave(const Bytes& start, u64 at, u64 fileSize, Wave& wave);

/// The sound as a WAV file with 16 bits. The samples are read from `file` when they are needed.
NodePtr wavOf(std::string name, const NodePtr& file, const Wave& wave);

} // namespace yadt
