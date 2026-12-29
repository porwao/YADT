// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

#ifdef __SWITCH__
extern "C" {
#include <switch/crypto/sha256.h>
}
#endif

namespace yadt {

using Hash = std::array<u8, 32>;

/// SHA-256. On the console the processor does the work, at several GB per second.
class Sha256 {
public:
    Sha256();
    void update(const void* data, std::size_t size);
    Hash finish();
    static Hash of(const void* data, std::size_t size);
private:
#ifdef __SWITCH__
    ::Sha256Context context_;
#else
    void block(const u8* data);
    u32 state_[8];
    u64 total_ = 0;
    u8 pending_[64];
#endif
};

} // namespace yadt
