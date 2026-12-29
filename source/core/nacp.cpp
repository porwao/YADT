// SPDX-License-Identifier: GPL-3.0-or-later
#include "nacp.hpp"

#include <zlib.h>

namespace yadt {

struct Language {
    const char* code;
    const char* icon;
};
/// In the order of the title list.
static const Language languages[] = {
    { "en-us", "AmericanEnglish" }, { "en-gb", "BritishEnglish" }, { "ja", "Japanese" }, { "fr", "French" }, { "de", "German" },
    { "es-419", "LatinAmericanSpanish" }, { "es", "Spanish" }, { "it", "Italian" }, { "nl", "Dutch" }, { "fr-ca", "CanadianFrench" },
    { "pt", "Portuguese" }, { "ru", "Russian" }, { "ko", "Korean" }, { "zh-hant", "TraditionalChinese" },
    { "zh-hans", "SimplifiedChinese" }, { "pt-br", "BrazilianPortuguese" }, { "pl", "Polish" }, { "th", "Thai" },
};
constexpr std::size_t LanguageCount = sizeof(languages) / sizeof(languages[0]);

constexpr std::size_t TitlesSize = 0x3000, EntrySize = 0x300, NameSize = 0x200, CompressedEntries = 32;

static Bytes inflateTitles(const u8* titles)
{
    const std::size_t size = titles[0] | titles[1] << 8;
    if (!size || size > TitlesSize - 2)
        return {};
    Bytes out(CompressedEntries * EntrySize);
    z_stream stream = {};
    if (inflateInit2(&stream, -15) != Z_OK)
        return {};
    stream.next_in = const_cast<Bytef*>(titles + 2);
    stream.avail_in = size;
    stream.next_out = out.data();
    stream.avail_out = out.size();
    const int result = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    return result == Z_STREAM_END ? out : Bytes();
}

Nacp parseNacp(const Bytes& data)
{
    Nacp nacp;
    if (data.size() < NacpSize)
        return nacp;
    const auto text = [](const u8* at, std::size_t size) {
        const char* start = reinterpret_cast<const char*>(at);
        return std::string(start, strnlen(start, size));
    };
    const Bytes entries = data[0x3215] == 1 ? inflateTitles(data.data()) : Bytes(data.begin(), data.begin() + TitlesSize);
    for (std::size_t i = 0; i < entries.size() / EntrySize; i++) {
        const u8* entry = &entries[i * EntrySize];
        Nacp::Name name { i < LanguageCount ? languages[i].code : "", text(entry, NameSize), text(entry + NameSize, EntrySize - NameSize) };
        if (!name.name.empty())
            nacp.names.push_back(std::move(name));
    }
    nacp.displayVersion = text(&data[0x3060], 0x10);
    return nacp;
}

const Nacp::Name* Nacp::best(const std::string& language) const
{
    for (const auto& name : names)
        if (name.language == language)
            return &name;
    const std::string base = language.substr(0, language.find('-'));
    for (const auto& name : names)
        if (name.language.substr(0, name.language.find('-')) == base)
            return &name;
    return names.empty() ? nullptr : &names.front();
}

std::string iconLanguage(const std::string& fileName)
{
    for (const auto& language : languages)
        if (fileName == std::string("icon_") + language.icon + ".dat")
            return language.code;
    return "";
}

} // namespace yadt
