// SPDX-License-Identifier: GPL-3.0-or-later
// Archives and packed files as games have them.
#pragma once

#include "../source/core/common.hpp"

#include <algorithm>
#include <zstd.h>

namespace packing {

using namespace yadt;

inline void text(Bytes& out, const std::string& letters) { out.insert(out.end(), letters.begin(), letters.end()); }
inline void align(Bytes& out, std::size_t to) { out.resize(alignUp(out.size(), to)); }

inline Bytes sarc(const std::vector<std::pair<std::string, Bytes>>& files)
{
    Bytes names, table, data;
    for (const auto& file : files) {
        align(data, 0x20);
        appendLe<u32>(table, 0);
        appendLe<u32>(table, 1 << 24 | names.size() / 4);
        appendLe<u32>(table, data.size());
        data.insert(data.end(), file.second.begin(), file.second.end());
        appendLe<u32>(table, data.size());
        text(names, file.first);
        names.push_back(0);
        align(names, 4);
    }
    Bytes out;
    text(out, "SARC");
    appendLe<u16>(out, 0x14);
    appendLe<u16>(out, 0xfeff);
    const u32 start = alignUp(0x14 + 0x0c + table.size() + 8 + names.size(), 0x100);
    appendLe<u32>(out, start + data.size());
    appendLe<u32>(out, start);
    appendLe<u32>(out, 0x100);
    text(out, "SFAT");
    appendLe<u16>(out, 0x0c);
    appendLe<u16>(out, files.size());
    appendLe<u32>(out, 101);
    out.insert(out.end(), table.begin(), table.end());
    text(out, "SFNT");
    appendLe<u32>(out, 8);
    out.insert(out.end(), names.begin(), names.end());
    out.resize(start);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

inline Bytes zstd(const Bytes& data)
{
    Bytes out(ZSTD_compressBound(data.size()));
    out.resize(ZSTD_compress(out.data(), out.size(), data.data(), data.size(), 3));
    return out;
}

/// Looks for repetitions in the last few bytes only, which is enough to have all kinds of codes.
inline Bytes yaz0(const Bytes& data)
{
    Bytes out;
    text(out, "Yaz0");
    for (int i = 3; i >= 0; i--)
        out.push_back(static_cast<u8>(data.size() >> (8 * i)));
    out.resize(16);
    for (std::size_t at = 0; at < data.size();) {
        const std::size_t kinds = out.size();
        out.push_back(0);
        for (int bit = 7; bit >= 0 && at < data.size(); bit--) {
            std::size_t best = 0, from = 0;
            for (std::size_t back = 1; back <= std::min<std::size_t>(at, 64); back++) {
                std::size_t same = 0;
                while (same < 0x111 && at + same < data.size() && data[at + same] == data[at + same - back])
                    same++;
                if (same > best)
                    best = same, from = back;
            }
            if (best < 3) {
                out[kinds] |= 1 << bit;
                out.push_back(data[at++]);
                continue;
            }
            const u32 back = from - 1;
            out.push_back((best < 0x12 ? (best - 2) << 4 : 0) | back >> 8);
            out.push_back(back & 0xff);
            if (best >= 0x12)
                out.push_back(best - 0x12);
            at += best;
        }
    }
    return out;
}

} // namespace packing
