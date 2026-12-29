// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace yadt {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s64 = std::int64_t;
using Bytes = std::vector<u8>;

/// Something could not be read, written or opened. `code` is the console's result, if any.
struct Error : std::runtime_error {
    u32 code;
    explicit Error(const std::string& what, u32 code = 0) : std::runtime_error(what), code(code) {}
};

/// The user stopped the job.
struct Cancelled : Error {
    Cancelled() : Error("Cancelled") {}
};

template <typename T>
T getLe(const void* data)
{
    const u8* p = static_cast<const u8*>(data);
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); i++)
        value |= static_cast<T>(static_cast<T>(p[i]) << (8 * i));
    return value;
}

template <typename T>
void putLe(void* data, T value)
{
    u8* p = static_cast<u8*>(data);
    for (std::size_t i = 0; i < sizeof(T); i++)
        p[i] = static_cast<u8>(value >> (8 * i));
}

template <typename T, typename Buffer>
void appendLe(Buffer& out, T value)
{
    for (std::size_t i = 0; i < sizeof(T); i++)
        out.push_back(static_cast<typename Buffer::value_type>(static_cast<u8>(value >> (8 * i))));
}

constexpr u64 alignUp(u64 value, u64 to) { return (value + to - 1) / to * to; }

std::string hex(const void* data, std::size_t size);
/// Empty when `text` is not made of hex digits.
Bytes unhex(const std::string& text);
/// 16 upper-case digits, the way the console community writes IDs.
std::string titleId(u64 id);
/// "1.5 GB"
std::string sizeText(u64 bytes);
/// "2002-1004 (0x7D802)": the form the console shows and the form tools use.
std::string resultText(u32 result);
/// What a result means, when it is one of those a dump commonly meets; else empty.
std::string resultHint(u32 result);

/// A name that every PC and the console's SD card can hold: no path characters and no trailing
/// dots or spaces. With `ascii`, letters like é lose their accent and other characters go too.
///
/// kaiHEN cannot show SD card files with other than ASCII names: dumps of games with Japanese
/// characters in the name used up the card while the folder looked empty (KaiDump issue 10).
std::string safeName(const std::string& name, bool ascii);
/// Writes the bytes that a name on the SD card cannot have as %XX. Reversible, unlike safeName.
std::string escapeName(const std::string& name);

} // namespace yadt
