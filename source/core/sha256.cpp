// SPDX-License-Identifier: GPL-3.0-or-later
#include "sha256.hpp"

#include <algorithm>

namespace yadt {

#ifdef __SWITCH__

Sha256::Sha256() { sha256ContextCreate(&context_); }
void Sha256::update(const void* data, std::size_t size) { sha256ContextUpdate(&context_, data, size); }
Hash Sha256::finish()
{
    Hash hash;
    sha256ContextGetHash(&context_, hash.data());
    return hash;
}

#else

static const u32 K[64] = { 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb,
    0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f,
    0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

Sha256::Sha256()
{
    static const u32 start[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    std::memcpy(state_, start, sizeof(state_));
}

static u32 rotate(u32 x, int by) { return x >> by | x << (32 - by); }

void Sha256::block(const u8* data)
{
    u32 w[64];
    for (int i = 0; i < 16; i++)
        w[i] = static_cast<u32>(data[i * 4]) << 24 | data[i * 4 + 1] << 16 | data[i * 4 + 2] << 8 | data[i * 4 + 3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + w[i - 7] + (rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ w[i - 15] >> 3)
            + (rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ w[i - 2] >> 10);
    u32 a = state_[0], b = state_[1], c = state_[2], d = state_[3], e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int i = 0; i < 64; i++) {
        const u32 one = h + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        const u32 two = (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + one; d = c; c = b; b = a; a = one + two;
    }
    const u32 add[8] = { a, b, c, d, e, f, g, h };
    for (int i = 0; i < 8; i++)
        state_[i] += add[i];
}

void Sha256::update(const void* data, std::size_t size)
{
    const u8* p = static_cast<const u8*>(data);
    std::size_t have = total_ % 64;
    total_ += size;
    if (have) {
        const std::size_t take = std::min<std::size_t>(64 - have, size);
        std::memcpy(pending_ + have, p, take);
        p += take;
        size -= take;
        if (have + take < 64)
            return;
        block(pending_);
    }
    for (; size >= 64; p += 64, size -= 64)
        block(p);
    if (size)
        std::memcpy(pending_, p, size);
}

Hash Sha256::finish()
{
    const u64 bits = total_ * 8;
    const u8 one = 0x80, zeros[64] = {};
    update(&one, 1);
    update(zeros, (120 - total_ % 64) % 64);
    u8 length[8];
    for (int i = 0; i < 8; i++)
        length[i] = static_cast<u8>(bits >> (56 - 8 * i));
    update(length, 8);
    Hash hash;
    for (int i = 0; i < 32; i++)
        hash[i] = static_cast<u8>(state_[i / 4] >> (24 - 8 * (i % 4)));
    return hash;
}

#endif

Hash Sha256::of(const void* data, std::size_t size)
{
    Sha256 sha;
    sha.update(data, size);
    return sha.finish();
}

} // namespace yadt
