// SPDX-License-Identifier: GPL-3.0-or-later
#include "common.hpp"

#include <algorithm>
#include <cstdio>

namespace yadt {

std::string hex(const void* data, std::size_t size)
{
    static const char digits[] = "0123456789abcdef";
    const u8* p = static_cast<const u8*>(data);
    std::string text;
    text.reserve(size * 2);
    for (std::size_t i = 0; i < size; i++) {
        text += digits[p[i] >> 4];
        text += digits[p[i] & 15];
    }
    return text;
}

Bytes unhex(const std::string& text)
{
    const auto digit = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    Bytes out;
    if (text.size() % 2)
        return out;
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int high = digit(text[i]), low = digit(text[i + 1]);
        if (high < 0 || low < 0)
            return {};
        out.push_back(static_cast<u8>(high << 4 | low));
    }
    return out;
}

std::string titleId(u64 id)
{
    char text[17];
    std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(id));
    return text;
}

std::string sizeText(u64 bytes)
{
    static const char* const units[] = { "bytes", "KB", "MB", "GB", "TB" };
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024 && unit < 4) {
        value /= 1024;
        unit++;
    }
    char text[32];
    std::snprintf(text, sizeof(text), unit ? "%.1f %s" : "%.0f %s", value, units[unit]);
    return text;
}

std::string resultText(u32 result)
{
    char text[40];
    std::snprintf(text, sizeof(text), "%04u-%04u (0x%X)", 2000 + (result & 0x1ff), result >> 9 & 0x1fff, result);
    return text;
}

std::string resultHint(u32 result)
{
    // Above bit 21, kaiHEN and newer firmware add details that make no difference here.
    switch (result & 0x3fffff) {
        case 0x7d802: return "the console has no licence for this loaded; start kaiHEN through this very game and try again";
        case 0x1559: return "this is only the difference to the base game, which the console joins only while the game runs";
        case 0x7d202: return "there is no such part";
        case 0x320002: return "the system does not allow this";
        case 0x2ee202: return "this console has no such storage, or does not allow it";
        case 0xf601: return "the console's file service hung up on this request";
        case 0xe02: return "the system is using this at the moment";
        case 0x39a02: case 0x339a02: return "the system does not know this program";
        case 0x1491: case 0x691: return "the licence is not ready; start kaiHEN through this very game and try again";
        case 0x202: return "not found";
        case 0x408: return "the system does not find this program there";
        case 0x235e02: return "the system knows this file under another program";
        case 0x219: return "";
        case 0xd401: return "the app asked for memory that it does not have";
        case 0x6e410: return "the system's sharing service was busy (2016-0892)";
    }
    return "";
}

/// Reads one UTF-8 character; 0xFFFD for broken text.
static u32 nextChar(const std::string& text, std::size_t& at)
{
    const u8 first = text[at++];
    if (first < 0x80)
        return first;
    const int more = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : first >= 0xc0 ? 1 : 0;
    u32 value = more == 3 ? first & 7 : more == 2 ? first & 15 : first & 31;
    if (!more)
        return 0xfffd;
    for (int i = 0; i < more; i++) {
        if (at >= text.size() || (static_cast<u8>(text[at]) & 0xc0) != 0x80)
            return 0xfffd;
        value = value << 6 | (text[at++] & 0x3f);
    }
    return value;
}

/// The plain letters for an accented one; empty when there are none.
static const char* plainLetters(u32 c)
{
    static const char* const latin1[] = { // From U+00C0.
        "A", "A", "A", "A", "A", "A", "AE", "C", "E", "E", "E", "E", "I", "I", "I", "I", "D", "N", "O", "O", "O", "O", "O", "x",
        "O", "U", "U", "U", "U", "Y", "Th", "ss", "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
        "d", "n", "o", "o", "o", "o", "o", "-", "o", "u", "u", "u", "u", "y", "th", "y" };
    if (c >= 0xc0 && c <= 0xff)
        return latin1[c - 0xc0];
    switch (c) {
        case 0x100: case 0x102: case 0x104: return "A";
        case 0x101: case 0x103: case 0x105: return "a";
        case 0x112: return "E";
        case 0x113: case 0x119: return "e";
        case 0x141: return "L";
        case 0x142: return "l";
        case 0x14c: return "O";
        case 0x14d: return "o";
        case 0x152: return "OE";
        case 0x153: return "oe";
        case 0x15a: case 0x160: return "S";
        case 0x15b: case 0x161: return "s";
        case 0x16a: return "U";
        case 0x16b: return "u";
        case 0x179: case 0x17b: case 0x17d: return "Z";
        case 0x17a: case 0x17c: case 0x17e: return "z";
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return "-";
        case 0x2018: case 0x2019: case 0x201b: return "'";
        case 0x2026: return "...";
        case 0x2160: return "I";
        case 0x2161: return "II";
        case 0x2162: return "III";
        case 0x2163: return "IV";
        case 0x2164: return "V";
        case 0x3000: case 0xa0: return " ";
    }
    return "";
}

static bool isForbidden(u32 c)
{
    return c < 0x20 || c == 0x7f || (c < 0x80 && std::strchr("<>:\"/\\|?*", static_cast<int>(c)));
}

std::string safeName(const std::string& name, bool ascii)
{
    std::string out;
    for (std::size_t at = 0; at < name.size();) {
        const std::size_t start = at;
        const u32 c = nextChar(name, at);
        if (isForbidden(c))
            out += c == ':' ? " -" : c < 0x20 ? "" : "_";
        else if (c < 0x80)
            out += static_cast<char>(c);
        else if (ascii)
            out += plainLetters(c);
        else if (c != 0xfffd)
            out.append(name, start, at - start);
    }
    // Single spaces, and none at the ends; Windows drops dots at the end.
    std::string tidy;
    for (const char c : out)
        if (c != ' ' || (!tidy.empty() && tidy.back() != ' '))
            tidy += c;
    std::size_t length = std::min<std::size_t>(tidy.size(), 120);
    while (length && length < tidy.size() && (static_cast<u8>(tidy[length]) & 0xc0) == 0x80)
        length--;
    while (length && (tidy[length - 1] == ' ' || tidy[length - 1] == '.'))
        length--;
    tidy.resize(length);
    return tidy;
}

std::string escapeName(const std::string& name)
{
    std::string out;
    for (std::size_t i = 0; i < name.size(); i++) {
        const u8 c = name[i];
        const bool last = i + 1 == name.size() && (c == ' ' || c == '.');
        if (c >= 0x80 || c == '%' || isForbidden(c) || last) {
            char text[4];
            std::snprintf(text, sizeof(text), "%%%02X", c);
            out += text;
        } else
            out += static_cast<char>(c);
    }
    return out;
}

} // namespace yadt
