// SPDX-License-Identifier: GPL-3.0-or-later
#include "packed.hpp"

#include <algorithm>
#include <zstd.h>

namespace yadt {

Bytes startOf(const NodePtr& file, std::size_t size)
{
    Bytes start(std::min<u64>(size, file->size()));
    if (!start.empty())
        file->open()->read(0, start.data(), start.size());
    return start;
}

namespace {

constexpr u32 ZstdMagic = 0xfd2fb528;

Bytes unpackZstd(const Bytes& in, u64 wanted, u64 limit, const Bytes& dictionary)
{
    const std::unique_ptr<ZSTD_DCtx, size_t (*)(ZSTD_DCtx*)> context(ZSTD_createDCtx(), ZSTD_freeDCtx);
    if (!context)
        throw Error("Out of memory");
    if (!dictionary.empty() && ZSTD_isError(ZSTD_DCtx_loadDictionary(context.get(), dictionary.data(), dictionary.size())))
        throw Error("Cannot unpack it: the dictionary of its game is damaged");
    Bytes out;
    const u64 whole = ZSTD_getFrameContentSize(in.data(), in.size());
    if (whole <= limit) // Else it is unknown, or too large anyway.
        out.reserve(std::min(whole, wanted));
    ZSTD_inBuffer input = { in.data(), in.size(), 0 };
    while (out.size() < wanted) {
        const std::size_t before = out.size();
        out.resize(std::min<u64>(before + 0x100000, wanted));
        ZSTD_outBuffer output = { &out[before], out.size() - before, 0 };
        const std::size_t result = ZSTD_decompressStream(context.get(), &output, &input);
        out.resize(before + output.pos);
        if (ZSTD_isError(result))
            throw Error(std::string("Cannot unpack it: ") + ZSTD_getErrorName(result));
        if (!result && input.pos == input.size)
            break;
        if (!output.pos && input.pos == input.size)
            throw Error("Cannot unpack it: it is cut off");
        if (out.size() > limit)
            throw Error("It is too large");
    }
    return out;
}

Bytes unpackYaz0(const Bytes& in, u64 wanted)
{
    Bytes out;
    out.reserve(wanted);
    std::size_t at = 16;
    const auto next = [&in, &at] {
        if (at >= in.size())
            throw Error("Cannot unpack it: it is cut off");
        return in[at++];
    };
    while (out.size() < wanted) {
        const u8 kinds = next();
        for (int bit = 7; bit >= 0 && out.size() < wanted; bit--) {
            if (kinds >> bit & 1) {
                out.push_back(next());
                continue;
            }
            const u8 a = next(), b = next();
            const std::size_t back = ((a & 15) << 8 | b) + 1, count = a >> 4 ? (a >> 4) + 2 : next() + 0x12;
            if (back > out.size())
                throw Error("Cannot unpack it: it is damaged");
            for (std::size_t i = 0; i < count && out.size() < wanted; i++)
                out.push_back(out[out.size() - back]);
        }
    }
    return out;
}

} // namespace

bool isPacked(const Bytes& start)
{
    return start.size() >= 16 && (getLe<u32>(start.data()) == ZstdMagic || !std::memcmp(start.data(), "Yaz0", 4));
}

u32 dictionaryFor(const Bytes& start) { return ZSTD_getDictID_fromFrame(start.data(), start.size()); }

Bytes unpack(const NodePtr& file, u64 limit, u64 onlyStart, const Bytes& dictionary)
{
    if (file->size() > limit)
        throw Error("It is too large");
    const Bytes in = file->readAll(limit);
    if (!isPacked(in))
        throw Error("It is not packed");
    if (getLe<u32>(in.data()) == ZstdMagic)
        return unpackZstd(in, std::min(onlyStart, limit + 1), limit, dictionary);
    const u64 size = in[4] << 24 | in[5] << 16 | in[6] << 8 | in[7];
    if (size > limit)
        throw Error("It is too large");
    return unpackYaz0(in, std::min(onlyStart, size));
}

Nodes openSarc(const NodePtr& file)
{
    const Bytes head = startOf(file, 0x14);
    const auto bad = [] { return Error("The archive is damaged"); };
    if (head.size() < 0x14 || std::memcmp(head.data(), "SARC", 4) || getLe<u16>(&head[6]) != 0xfeff)
        throw bad();
    const u64 data = getLe<u32>(&head[0x0c]);
    if (data > file->size() || data > 0x1000000)
        throw bad();
    const Bytes table = startOf(file, data);
    const u64 files = getLe<u16>(&head[4]);
    if (files + 0x0c > table.size() || std::memcmp(&table[files], "SFAT", 4))
        throw bad();
    const u32 count = getLe<u16>(&table[files + 6]);
    const u64 names = files + 0x0c + count * 0x10ULL;
    if (names + 8 > table.size())
        throw bad();
    Nodes nodes;
    for (u32 i = 0; i < count; i++) {
        const u8* entry = &table[files + 0x0c + i * 0x10ULL];
        const u32 attributes = getLe<u32>(entry + 4);
        const u64 start = data + getLe<u32>(entry + 8), end = data + getLe<u32>(entry + 12);
        if (start > end || end > file->size())
            throw bad();
        const u64 at = names + 8 + (attributes & 0xffffff) * 4ULL;
        std::string name = "File " + std::to_string(i + 1);
        if (attributes && at < table.size())
            name.assign(reinterpret_cast<const char*>(&table[at]), strnlen(reinterpret_cast<const char*>(&table[at]), table.size() - at));
        nodes.push_back(Node::file(name, end - start, [file, start, size = end - start] { return partOf(std::make_shared<SharedReader>(file->open()), start, size); }));
    }
    return nodes;
}

} // namespace yadt
