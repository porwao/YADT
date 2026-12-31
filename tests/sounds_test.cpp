// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sounds out of made-up archives, and folders as TAR on the SD card.
//
//   sounds_test <folder>     used as a made-up SD card; the sounds stay there, to compare them with
//                            what other programs make of them
#include "sample.hpp"

#include "../source/core/output.hpp"
#include "../source/core/packed.hpp"
#include "../source/core/sounds.hpp"
#include "../source/core/wave.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <sstream>
#include <sys/stat.h>
#include <zstd.h>

using namespace yadt;

static int failed = 0;
#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            failed++;                                                        \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);       \
        }                                                                    \
    } while (0)

using Samples = std::vector<std::int16_t>;

// Making sounds

static void text(Bytes& out, const std::string& letters) { out.insert(out.end(), letters.begin(), letters.end()); }
static void align(Bytes& out, std::size_t to) { out.resize(alignUp(out.size(), to)); }

struct Coded {
    Bytes data;
    std::int16_t factors[16] = {};
    Samples samples; ///< What has to come out, by the rules of the format.
};

/// Random ADPCM: every frame is a valid one. The sound is noise, but any mistake in decoding shows.
static Coded adpcm(u32 count, u64 seed)
{
    Coded coded;
    const int factors[16] = { 0, 0, 2048, 0, 0, 2048, 1024, 512, 3000, -1200, 3600, -1700, -900, 300, 1800, -900 };
    for (int i = 0; i < 16; i++)
        coded.factors[i] = static_cast<std::int16_t>(factors[i]);
    coded.data.resize((count + 13) / 14 * 8);
    sample::Pattern(seed).read(0, coded.data.data(), coded.data.size());
    int a = 0, b = 0;
    for (u32 frame = 0; frame * 14 < count; frame++) {
        u8* bytes = &coded.data[frame * 8];
        bytes[0] = (bytes[0] & 0x70) | (bytes[0] & 15) % 12;
        const int scale = 1 << (bytes[0] & 15), pair = bytes[0] >> 4;
        for (u32 i = 0; i < 14 && frame * 14 + i < count; i++) {
            int nibble = i % 2 ? bytes[1 + i / 2] % 16 : bytes[1 + i / 2] / 16;
            if (nibble > 7)
                nibble -= 16;
            const double exact = std::floor((nibble * scale * 2048.0 + 1024 + factors[pair * 2] * a + factors[pair * 2 + 1] * b) / 2048);
            b = a;
            a = static_cast<int>(std::max(-32768.0, std::min(32767.0, exact)));
            coded.samples.push_back(static_cast<std::int16_t>(a));
        }
    }
    coded.data.resize(count / 14 * 8 + (count % 14 ? 1 + (count % 14 + 1) / 2 : 0));
    return coded;
}

static Coded pcm(u32 count, u64 seed, bool wide)
{
    Coded coded;
    coded.data.resize(count * (wide ? 2 : 1));
    sample::Pattern(seed).read(0, coded.data.data(), coded.data.size());
    for (u32 i = 0; i < count; i++)
        coded.samples.push_back(static_cast<std::int16_t>(wide ? getLe<u16>(&coded.data[2 * i]) : coded.data[i] << 8));
    return coded;
}

static void header(Bytes& out, const char* magic, u32 version, const std::vector<std::pair<u16, Bytes>>& blocks)
{
    Bytes head;
    text(head, magic);
    appendLe<u16>(head, 0xfeff);
    const u32 size = alignUp(0x14 + blocks.size() * 12, 0x20);
    appendLe<u16>(head, size);
    appendLe<u32>(head, version);
    u32 whole = size;
    for (const auto& block : blocks)
        whole += block.second.size();
    appendLe<u32>(head, whole);
    appendLe<u16>(head, blocks.size());
    appendLe<u16>(head, 0);
    u32 at = size;
    for (const auto& block : blocks) {
        appendLe<u16>(head, block.first);
        appendLe<u16>(head, 0);
        appendLe<u32>(head, at);
        appendLe<u32>(head, block.second.size());
        at += block.second.size();
    }
    align(head, 0x20);
    out = head;
    for (const auto& block : blocks)
        out.insert(out.end(), block.second.begin(), block.second.end());
}
static void reference(Bytes& out, u16 id, u32 offset)
{
    appendLe<u16>(out, id);
    appendLe<u16>(out, 0);
    appendLe<u32>(out, offset);
}
static Bytes block(const char* magic, const Bytes& body)
{
    Bytes out;
    text(out, magic);
    appendLe<u32>(out, 0);
    out.insert(out.end(), body.begin(), body.end());
    align(out, 0x20);
    putLe<u32>(&out[4], out.size());
    return out;
}

static Bytes bfwav(int codec, u32 rate, const std::vector<Coded>& channels, bool loop = false)
{
    const u32 count = channels[0].samples.size(), n = channels.size();
    Bytes info, data;
    for (const u8 byte : { codec, loop ? 1 : 0, 0, 0 })
        info.push_back(byte);
    appendLe<u32>(info, rate);
    appendLe<u32>(info, loop ? 20 : 0);
    appendLe<u32>(info, count);
    appendLe<u32>(info, 0);
    appendLe<u32>(info, n);
    const u32 table = 4 + n * 8; // After the number and the references.
    for (u32 i = 0; i < n; i++)
        reference(info, 0x7100, table + i * 0x14);
    data.resize(0x18); // The samples begin at a round number.
    Bytes entries, factors;
    for (u32 i = 0; i < n; i++) {
        align(data, 8);
        reference(entries, 0x1f00, data.size());
        reference(entries, codec == 2 ? 0x0300 : 0, codec == 2 ? (n - i) * 0x14 + i * 0x2e : 0xffffffff);
        appendLe<u32>(entries, 0);
        for (const auto factor : channels[i].factors)
            appendLe<u16>(factors, static_cast<u16>(factor));
        factors.resize(factors.size() + 14);
        data.insert(data.end(), channels[i].data.begin(), channels[i].data.end());
    }
    info.insert(info.end(), entries.begin(), entries.end());
    if (codec == 2)
        info.insert(info.end(), factors.begin(), factors.end());
    Bytes out;
    header(out, "FWAV", 0x10200, { { 0x7000, block("INFO", info) }, { 0x7001, block("DATA", data) } });
    return out;
}

static Bytes bwav(int codec, u32 rate, const std::vector<Coded>& channels, bool loop = false, bool beginning = false)
{
    Bytes out;
    text(out, "BWAV");
    appendLe<u16>(out, 0xfeff);
    appendLe<u16>(out, 1);
    appendLe<u32>(out, 0x12345678);
    appendLe<u16>(out, beginning);
    appendLe<u16>(out, channels.size());
    const u32 count = channels[0].samples.size();
    u32 at = alignUp(0x10 + channels.size() * 0x4c, 0x40);
    for (std::size_t i = 0; i < channels.size(); i++) {
        appendLe<u16>(out, codec);
        appendLe<u16>(out, i);
        appendLe<u32>(out, rate);
        appendLe<u32>(out, beginning ? count * 10 : count);
        appendLe<u32>(out, count);
        for (const auto factor : channels[i].factors)
            appendLe<u16>(out, static_cast<u16>(factor));
        appendLe<u32>(out, at);
        appendLe<u32>(out, at);
        appendLe<u32>(out, 1);
        appendLe<u32>(out, loop ? count : 0xffffffff);
        appendLe<u32>(out, loop ? 30 : 0);
        appendLe<u16>(out, 0);
        appendLe<u32>(out, 0);
        appendLe<u16>(out, 0);
        at += alignUp(channels[i].data.size(), 0x40);
    }
    for (const auto& channel : channels) {
        align(out, 0x40);
        out.insert(out.end(), channel.data.begin(), channel.data.end());
    }
    return out;
}

static Bytes bfstm(u32 rate, const std::vector<Coded>& channels)
{
    constexpr u32 Block = 0x2000;
    const u32 count = channels[0].samples.size(), n = channels.size(), size = channels[0].data.size();
    const u32 blocks = (size + Block - 1) / Block, last = size - (blocks - 1) * Block, padded = alignUp(last, 0x20);
    Bytes stream = { 2, 1, static_cast<u8>(n), 0 };
    for (const u32 value : { rate, 28u, count, blocks, Block, 14336u, last, count - (blocks - 1) * 14336, padded, 4u, 14336u })
        appendLe<u32>(stream, value);
    reference(stream, 0x1f00, 0x18);
    Bytes info;
    reference(info, 0x4100, 0x18);
    reference(info, 0, 0xffffffff);
    reference(info, 0x0101, 0x18 + stream.size());
    info.insert(info.end(), stream.begin(), stream.end());
    appendLe<u32>(info, n);
    for (u32 i = 0; i < n; i++)
        reference(info, 0x4102, 4 + n * 8 + i * 8);
    for (u32 i = 0; i < n; i++)
        reference(info, 0x0300, (n - i) * 8 + i * 0x20);
    for (const auto& channel : channels)
        for (const auto factor : channel.factors)
            appendLe<u16>(info, static_cast<u16>(factor));
    Bytes data(0x18);
    for (u32 b = 0; b < blocks; b++)
        for (const auto& channel : channels) {
            const auto from = channel.data.begin() + b * Block;
            data.insert(data.end(), from, from + (b + 1 == blocks ? last : Block));
            if (b + 1 == blocks)
                data.resize(data.size() + padded - last);
        }
    Bytes out;
    header(out, "FSTM", 0x30000, { { 0x4000, block("INFO", info) }, { 0x4002, block("DATA", data) } });
    return out;
}

// Archives

static Bytes referenceTable(u16 id, const std::vector<Bytes>& entries)
{
    Bytes out;
    appendLe<u32>(out, entries.size());
    u32 at = 4 + entries.size() * 8;
    for (const auto& entry : entries) {
        reference(out, id, at);
        at += entry.size();
    }
    for (const auto& entry : entries)
        out.insert(out.end(), entry.begin(), entry.end());
    return out;
}

/// A file block, and where each file is in it.
static Bytes fileBlock(const std::vector<Bytes>& files, std::vector<u32>& places)
{
    Bytes body;
    for (const auto& file : files) {
        body.resize(alignUp(body.size() + 8, 0x20) - 8);
        places.push_back(body.size());
        body.insert(body.end(), file.begin(), file.end());
    }
    return block("FILE", body);
}

static Bytes bfwar(const std::vector<Bytes>& waves)
{
    std::vector<u32> places;
    const Bytes files = fileBlock(waves, places);
    Bytes info, out;
    appendLe<u32>(info, waves.size());
    for (std::size_t i = 0; i < waves.size(); i++) {
        reference(info, 0x1f00, places[i]);
        appendLe<u32>(info, waves[i].size());
    }
    header(out, "FWAR", 0x10000, { { 0x6800, block("INFO", info) }, { 0x6801, files } });
    return out;
}

/// Each sound plays one wave of the first archive, or several.
static Bytes bfwsd(const std::vector<std::vector<u32>>& sounds)
{
    Bytes ids, out;
    std::vector<Bytes> entries;
    u32 count = 0;
    for (const auto& waves : sounds) {
        std::vector<Bytes> notes;
        for (const u32 wave : waves) {
            appendLe<u32>(ids, 5 << 24 | 0);
            appendLe<u32>(ids, wave);
            Bytes note;
            appendLe<u32>(note, count++);
            appendLe<u32>(note, 0);
            notes.push_back(note);
        }
        Bytes entry;
        reference(entry, 0x4901, 0x18);
        reference(entry, 0x0101, 0x1c);
        reference(entry, 0x0101, 0x1c);
        appendLe<u32>(entry, 0);
        const Bytes table = referenceTable(0x4902, notes);
        entry.insert(entry.end(), table.begin(), table.end());
        entries.push_back(entry);
    }
    Bytes info;
    reference(info, 0x0100, 0x10);
    reference(info, 0x0101, 0x10 + 4 + ids.size());
    appendLe<u32>(info, count);
    info.insert(info.end(), ids.begin(), ids.end());
    const Bytes table = referenceTable(0x4900, entries);
    info.insert(info.end(), table.begin(), table.end());
    header(out, "FWSD", 0x10100, { { 0x6800, block("INFO", info) } });
    return out;
}

struct Named {
    std::string name;
    std::vector<u32> waves;
};
/// `grouped`: the waves are not in the archive itself, but in a group in it.
static Bytes bfsar(const std::vector<Named>& sounds, const std::vector<Bytes>& waves, bool grouped)
{
    std::vector<std::vector<u32>> played;
    Bytes strings, letters;
    appendLe<u32>(strings, sounds.size() + 1);
    std::vector<std::string> names;
    for (const auto& sound : sounds) {
        names.push_back(sound.name);
        played.push_back(sound.waves);
    }
    names.push_back("WAR_MENU");
    for (const auto& name : names) {
        reference(strings, 0x1f01, 4 + names.size() * 12 + letters.size());
        appendLe<u32>(strings, name.size() + 1);
        text(letters, name);
        letters.push_back(0);
    }
    strings.insert(strings.end(), letters.begin(), letters.end());
    Bytes strg;
    reference(strg, 0x2400, 0x10);
    reference(strg, 0x2401, 0x10);
    strg.insert(strg.end(), strings.begin(), strings.end());

    std::vector<Bytes> files = { bfwsd(played), bfwar(waves) };
    if (grouped) {
        std::vector<u32> inside;
        const Bytes content = fileBlock({ files[1] }, inside);
        Bytes place, group;
        appendLe<u32>(place, 1); // Which file it is.
        reference(place, 0x1f00, inside[0]);
        appendLe<u32>(place, files[1].size());
        header(group, "FGRP", 0x10000, { { 0x7800, block("INFO", referenceTable(0x7900, { place })) }, { 0x7801, content } });
        files[1] = group;
    }
    std::vector<u32> places;
    const Bytes content = fileBlock(files, places);
    const auto internal = [](u32 at, u32 size) {
        Bytes entry;
        reference(entry, 0x220c, 8);
        reference(entry, at == 0xffffffff ? 0 : 0x1f00, at);
        appendLe<u32>(entry, size);
        return entry;
    };
    std::vector<Bytes> fileEntries = { internal(places[0], files[0].size()) };
    if (grouped) // The waves' own entry leads nowhere; the group is the third file.
        fileEntries.push_back(internal(0xffffffff, 0xffffffff));
    fileEntries.push_back(internal(places[1], files[1].size()));

    std::vector<Bytes> soundEntries;
    for (std::size_t i = 0; i < sounds.size(); i++) {
        Bytes entry;
        appendLe<u32>(entry, 0);
        appendLe<u32>(entry, 4 << 24);
        appendLe<u32>(entry, 100);
        reference(entry, 0x2202, 0x1c);
        appendLe<u32>(entry, 1);
        appendLe<u32>(entry, i);
        appendLe<u32>(entry, i); // Its number in the BFWSD.
        appendLe<u32>(entry, 1);
        appendLe<u32>(entry, 0);
        soundEntries.push_back(entry);
    }
    Bytes war;
    appendLe<u32>(war, 1);
    appendLe<u32>(war, 0);
    appendLe<u32>(war, 1);
    appendLe<u32>(war, sounds.size());
    Bytes info;
    const std::vector<Bytes> tables = { referenceTable(0x2200, soundEntries), referenceTable(0x2204, {}), referenceTable(0x2206, {}), referenceTable(0x2207, { war }),
        referenceTable(0x2208, {}), referenceTable(0x2209, {}), referenceTable(0x220a, fileEntries), Bytes(0x10) };
    u32 at = tables.size() * 8;
    for (const auto& table : tables) {
        reference(info, 0x2100, at);
        at += table.size();
    }
    for (const auto& table : tables)
        info.insert(info.end(), table.begin(), table.end());
    Bytes out;
    header(out, "FSAR", 0x20400, { { 0x2000, block("STRG", strg) }, { 0x2001, block("INFO", info) }, { 0x2002, content } });
    return out;
}

static u32 crc(const std::string& name)
{
    u32 value = ~0u;
    for (const char c : name)
        for (int bit = 0; bit < 8; bit++)
            value = value >> 1 ^ (((value ^ (static_cast<u8>(c) >> bit)) & 1) ? 0xedb88320 : 0);
    return ~value;
}

static Bytes bars(const std::vector<std::pair<std::string, Bytes>>& sounds, bool wrongName)
{
    Bytes out;
    text(out, "BARS");
    appendLe<u32>(out, 0);
    appendLe<u16>(out, 0xfeff);
    appendLe<u16>(out, 0x0102);
    appendLe<u32>(out, sounds.size());
    for (const auto& sound : sounds)
        appendLe<u32>(out, crc(sound.first) ^ (wrongName ? 1 : 0));
    const std::size_t pairs = out.size();
    out.resize(out.size() + sounds.size() * 8);
    for (std::size_t i = 0; i < sounds.size(); i++) {
        putLe<u32>(&out[pairs + i * 8], out.size());
        Bytes about;
        text(about, "AMTA");
        appendLe<u16>(about, 0xfeff);
        appendLe<u16>(about, 0x0500);
        appendLe<u32>(about, 0);
        about.resize(0x40 + i);
        about.push_back('B'); // Something that looks like a letter right before the name.
        text(about, sounds[i].first);
        about.push_back(0);
        align(about, 4);
        putLe<u32>(&about[8], about.size());
        out.insert(out.end(), about.begin(), about.end());
    }
    for (std::size_t i = 0; i < sounds.size(); i++) {
        align(out, 0x40);
        putLe<u32>(&out[pairs + i * 8 + 4], out.size());
        out.insert(out.end(), sounds[i].second.begin(), sounds[i].second.end());
    }
    putLe<u32>(&out[4], out.size());
    return out;
}

static Bytes sarc(const std::vector<std::pair<std::string, Bytes>>& files)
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

static Bytes zstd(const Bytes& data)
{
    Bytes out(ZSTD_compressBound(data.size()));
    out.resize(ZSTD_compress(out.data(), out.size(), data.data(), data.size(), 3));
    return out;
}

/// Looks for repetitions in the last few bytes only, which is enough to have all kinds of codes.
static Bytes yaz0(const Bytes& data)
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

// Checking

/// Compares a WAV with the samples that belong in it, read in parts of any size.
static bool isWav(const NodePtr& node, u32 rate, const std::vector<Coded>& channels, bool loop = false)
{
    const Bytes wav = node->readAll();
    const u32 n = channels.size(), count = channels[0].samples.size();
    if (wav.size() != 44 + count * n * 2 + (loop ? 68 : 0) || std::memcmp(&wav[0], "RIFF", 4) || getLe<u32>(&wav[4]) != wav.size() - 8 || std::memcmp(&wav[8], "WAVEfmt ", 8)
        || getLe<u16>(&wav[22]) != n || getLe<u32>(&wav[24]) != rate || getLe<u32>(&wav[28]) != rate * n * 2 || getLe<u16>(&wav[34]) != 16 || getLe<u32>(&wav[40]) != count * n * 2)
        return false;
    for (u32 i = 0; i < count; i++)
        for (u32 c = 0; c < n; c++)
            if (static_cast<std::int16_t>(getLe<u16>(&wav[44 + (i * n + c) * 2])) != channels[c].samples[i])
                return false;
    // Here and there, back and forth.
    const ReaderPtr reader = node->open();
    for (u64 step = 1, at = 0; step < 40; step++, at = (at * 7919 + step * 104729) % wav.size()) {
        Bytes part(std::min<u64>(wav.size() - at, step * 1237));
        reader->read(at, part.data(), part.size());
        if (std::memcmp(part.data(), &wav[at], part.size()))
            return false;
    }
    bool ended = false;
    try {
        u8 byte;
        reader->read(wav.size(), &byte, 1);
    } catch (const Error&) {
        ended = true;
    }
    return ended;
}

static std::string listOf(const Nodes& nodes)
{
    std::string names;
    for (const auto& node : nodes)
        names += node->name() + (node->isFolder() ? "(" + listOf(node->children()) + ")" : "") + "|";
    return names;
}

static std::vector<std::string> problems;
static FoundSounds search(const Nodes& files)
{
    problems.clear();
    return findSounds(Node::folder("romfs", files), Job(), [](const std::string& text) { problems.push_back(text); });
}
static NodePtr called(const FoundSounds& found, const std::string& path) { return find(Node::folder("", found.sounds), path); }

static void singles(const std::string& card)
{
    const std::vector<Coded> mono = { adpcm(1000, 1) }, stereo = { adpcm(60001, 2), adpcm(60001, 3) }, wide = { pcm(777, 4, true), pcm(777, 5, true) }, narrow = { pcm(500, 6, false) },
                             music = { adpcm(14336 * 3 + 501, 7), adpcm(14336 * 3 + 501, 8) }, blocks = { adpcm(14336 * 2, 9) };
    const Nodes files = {
        Node::folder("snd", Nodes {
            Node::data("mono.bfwav", bfwav(2, 32000, mono)),
            Node::data("stereo.bfwav", bfwav(2, 48000, stereo, true)),
            Node::data("wide.bfwav", bfwav(1, 44100, wide)),
            Node::data("narrow.bfwav", bfwav(0, 8000, narrow)),
        }),
        Node::data("a.bwav", bwav(1, 48000, stereo, true)),
        Node::data("b.bwav", bwav(0, 24000, wide)),
        Node::data("music.bfstm", bfstm(48000, music)),
        Node::data("blocks.bfstm", bfstm(48000, blocks)),
    };
    const FoundSounds found = search(files);
    CHECK(problems.empty() && found.count == 8 && !found.unread);
    CHECK(listOf(found.sounds) == "mono.wav|stereo.wav|wide.wav|narrow.wav|a.wav|b.wav|music.wav|blocks.wav|");
    CHECK(listOf(found.originals) == "a.bwav|b.bwav|music.bfstm|blocks.bfstm|snd(mono.bfwav|stereo.bfwav|wide.bfwav|narrow.bfwav|)|");
    CHECK(isWav(called(found, "mono.wav"), 32000, mono));
    CHECK(isWav(called(found, "stereo.wav"), 48000, stereo, true));
    CHECK(isWav(called(found, "wide.wav"), 44100, wide));
    CHECK(isWav(called(found, "narrow.wav"), 8000, narrow));
    CHECK(isWav(called(found, "a.wav"), 48000, stereo, true));
    CHECK(isWav(called(found, "b.wav"), 24000, wide));
    CHECK(isWav(called(found, "music.wav"), 48000, music, true));
    CHECK(isWav(called(found, "blocks.wav"), 48000, blocks, true));
    const Bytes loop = called(found, "a.wav")->readAll();
    CHECK(!std::memcmp(&loop[loop.size() - 68], "smpl", 4) && getLe<u32>(&loop[loop.size() - 16]) == 30 && getLe<u32>(&loop[loop.size() - 12]) == 60000);
    CHECK(found.notes[0] == "snd/mono.bfwav: BFWAV: 1 x ADPCM, 1 sound");
    // For a comparison with other programs.
    Job job;
    copyTo(Node::folder("sounds", Nodes { Node::folder("wav", found.sounds), Node::folder("original", found.originals) }), card, CopyOptions(), job);
    CHECK(job.problems().empty());

    // A header that promises more than there is, at every length.
    const Bytes whole = bfwav(2, 32000, mono);
    for (std::size_t size = 0; size < whole.size(); size += size < 0x200 ? 1 : 37) {
        const Bytes cut(whole.begin(), whole.begin() + size);
        CHECK(!search({ Node::data("cut.bfwav", cut) }).count);
    }
    Wave wave;
    for (std::size_t at = 0; at < 0x120; at++) // Any damage may spoil the sound, but nothing else.
        for (const int with : { 0xff, 0x80, 1 }) {
            for (Bytes damaged : { bfwav(2, 32000, mono), bwav(1, 48000, mono), bfstm(48000, blocks) }) {
                damaged[at] ^= with;
                const NodePtr node = Node::data("damaged", damaged);
                if (readWave(damaged, 0, damaged.size(), wave) && wave.codec != Wave::Codec::Unknown)
                    wavOf("damaged.wav", node, wave)->readAll(1ULL << 32);
            }
        }
}

static void archives()
{
    std::vector<std::vector<Coded>> all;
    std::vector<Bytes> waves;
    for (int i = 0; i < 6; i++) {
        all.push_back({ adpcm(500 + i * 77, 20 + i) });
        if (i % 2)
            all.back().push_back(adpcm(500 + i * 77, 40 + i));
        waves.push_back(bfwav(2, 48000, all.back()));
    }
    // One wave has two names, one sound two waves, two names differ in case only, and the last wave has none.
    const std::vector<Named> names = { { "SE_CURSOR", { 0 } }, { "SE_DECIDE", { 1 } }, { "SE_CURSOR_ALSO", { 0 } }, { "SE_BOTH", { 2, 3 } }, { "se_decide", { 4 } } };
    for (const bool grouped : { false, true }) {
        const FoundSounds found = search({ Node::folder("sound", Nodes { Node::data("Menu.bfsar", bfsar(names, waves, grouped)) }), Node::text("other.txt", "no sound") });
        CHECK(problems.empty() && found.count == 7 && listOf(found.originals) == "sound(Menu.bfsar|)|");
        CHECK(listOf(found.sounds) == "SE_CURSOR.wav|SE_CURSOR_ALSO.wav|SE_DECIDE.wav|SE_BOTH.wav|SE_BOTH (2).wav|se_decide (2).wav|WAR_MENU 006.wav|");
        CHECK(isWav(called(found, "SE_CURSOR.wav"), 48000, all[0]) && isWav(called(found, "SE_CURSOR_ALSO.wav"), 48000, all[0]));
        CHECK(isWav(called(found, "SE_DECIDE.wav"), 48000, all[1]) && isWav(called(found, "se_decide (2).wav"), 48000, all[4]));
        CHECK(isWav(called(found, "SE_BOTH.wav"), 48000, all[2]) && isWav(called(found, "SE_BOTH (2).wav"), 48000, all[3]));
        CHECK(isWav(called(found, "WAR_MENU 006.wav"), 48000, all[5]));
        CHECK(found.notes.size() == 1 && found.notes[0] == "sound/Menu.bfsar: BFSAR 2.4.0: 6 x BFWAV ADPCM, 7 sounds");
    }
    // Damaged names: the sounds are there all the same.
    const Bytes good = bfsar(names, waves, true);
    std::size_t complete = 0;
    for (std::size_t at = 0x10; at < 0x600; at += 3) {
        Bytes damaged = good;
        damaged[at] ^= 0xff;
        const FoundSounds found = search({ Node::data("Menu.bfsar", damaged) });
        complete += found.count >= 5;
    }
    CHECK(complete > 500); // Of 507; the others hit a wave itself.

    const FoundSounds two = search({ Node::data("One.bfwar", bfwar(waves)), Node::data("Two.bars", bars({ { "UI_Ok", bwav(1, 48000, all[0]) }, { "UI_Back", bwav(0, 48000, { pcm(300, 60, true) }) } }, false)),
        Node::data("loose.bwav", bwav(1, 48000, all[1])) });
    CHECK(two.count == 9 && listOf(two.sounds) == "One(Sound 001.wav|Sound 002.wav|Sound 003.wav|Sound 004.wav|Sound 005.wav|Sound 006.wav|)|Two(UI_Ok.wav|UI_Back.wav|)|loose.wav|");
    CHECK(isWav(called(two, "Two/UI_Ok.wav"), 48000, all[0]) && isWav(called(two, "One/Sound 003.wav"), 48000, all[2]));
    const FoundSounds nameless = search({ Node::data("Two.bars", bars({ { "UI_Ok", bwav(1, 48000, all[0]) } }, true)) });
    CHECK(listOf(nameless.sounds) == "Sound 001.wav|");

    // What YADT does not know stays as it is.
    const Bytes strange = bwav(2, 48000, all[0]), beginning = bwav(1, 48000, all[1], false, true);
    const FoundSounds other = search({ Node::data("x.bars", bars({ { "Opus", strange }, { "Long", beginning } }, false)), Node::folder("sound", Nodes { Node::data("new.xyz", Bytes(100, 7)) }) });
    CHECK(other.count == 2 && other.unread == 1 && listOf(other.sounds) == "Opus.bwav|Long (only the beginning).wav|");
    CHECK(listOf(other.originals) == "x.bars|sound(new.xyz|)|");
    const Bytes kept = called(other, "Opus.bwav")->readAll();
    CHECK(kept.size() >= strange.size() && !std::memcmp(kept.data(), strange.data(), strange.size()));

    // Any name and no name, with sounds that every player knows.
    Bytes riff = called(two, "loose.wav")->readAll();
    const FoundSounds plain = search({ Node::data("ready.wav", riff), Node::data("without", riff), Node::text("music.ogg", "OggS and so on"), Node::text("picture.jpg", "no") });
    CHECK(plain.count == 3 && listOf(plain.sounds) == "ready.wav|without|music.ogg|" && called(plain, "ready.wav")->readAll() == riff);
}

static void packed()
{
    const std::vector<Coded> a = { adpcm(3000, 70) }, b = { adpcm(2000, 71), adpcm(2000, 72) };
    const Bytes inner = sarc({ { "sound/a.bwav", bwav(1, 48000, a) }, { "layout/x.bflyt", Bytes(5000, 1) }, { "sound/b.bwav", bwav(1, 32000, b) } });
    for (const auto& pack : { std::function<Bytes(const Bytes&)>(zstd), std::function<Bytes(const Bytes&)>(yaz0), std::function<Bytes(const Bytes&)>([](const Bytes& data) { return data; }) }) {
        CHECK(pack(inner) == inner || unpack(Node::data("x", pack(inner)), 0x100000) == inner);
        const FoundSounds found = search({ Node::data("all.pack", pack(inner)), Node::data("pictures.szs", pack(sarc({ { "x.bflyt", Bytes(100, 1) } }))) });
        CHECK(problems.empty() && listOf(found.sounds) == "a.wav|b.wav|" && listOf(found.originals) == "all.pack|");
        CHECK(isWav(called(found, "a.wav"), 48000, a) && isWav(called(found, "b.wav"), 32000, b));
    }
    const FoundSounds single = search({ Node::data("Menu.bars.zs", zstd(bars({ { "Ok", bwav(1, 48000, a) } }, false))) });
    CHECK(listOf(single.sounds) == "Ok.wav|" && isWav(called(single, "Ok.wav"), 48000, a));
    Bytes cut = zstd(inner);
    cut.resize(cut.size() / 2);
    CHECK(!search({ Node::data("sound.zs", cut) }).count && search({ Node::folder("sound", Nodes { Node::data("x.zs", cut) }) }).originals.size() == 1 && problems.size() == 1);
    for (std::size_t size = 16; size < 400; size += 7) {
        Bytes part = yaz0(inner);
        part.resize(size);
        bool told = false;
        try {
            unpack(Node::data("x", part), 0x100000);
        } catch (const Error&) {
            told = true;
        }
        CHECK(told);
    }
    CHECK(search({ sample::broken("x.bfsar", 5000), sample::broken("x.txt", 5000) }).count == 0 && problems.size() == 1);
}

/// Counts what a console would have open.
struct Opened {
    int now = 0, most = 0, times = 0;
};
static NodePtr openedFolder(const std::string& name, const std::shared_ptr<Opened>& opened, const Nodes& files)
{
    return Node::folder(name, [opened, files] {
        opened->times++;
        opened->most = std::max(opened->most, ++opened->now);
        const std::shared_ptr<void> held(nullptr, [opened](void*) { opened->now--; });
        Nodes nodes;
        for (const auto& file : files)
            nodes.push_back(Node::file(file->name(), file->size(), [file, held] { return file->open(); }));
        nodes.push_back(Node::folder("deeper", [files, held] { return files; }, false));
        return nodes;
    }, false);
}

static std::string textOf(const std::string& path)
{
    std::stringstream text;
    text << std::ifstream(path).rdbuf();
    return text.str();
}

static void tars(const std::string& card)
{
    const auto opened = std::make_shared<Opened>();
    Nodes titles;
    for (int i = 0; i < 40; i++)
        titles.push_back(openedFolder("title " + std::to_string(i), opened, { sample::pattern("main", 5000 + i, i), sample::pattern("other", 100, i + 1), Node::text("text", "x") }));
    const NodePtr tree = Node::folder("System", titles);
    const NodePtr light = sparing(tree);
    {
        const NodePtr plain = tarOf("a.tar", tree, "System");
        CHECK(opened->now == 40);
        const NodePtr spared = tarOf("a.tar", light, "System");
        CHECK(plain->readAll() == spared->readAll());
    }
    opened->most = opened->times = 0;
    const NodePtr tar = tarOf("a.tar", light, "System");
    CHECK(opened->now <= 1 && opened->most <= 2);
    opened->times = 0;
    tar->readAll();
    CHECK(opened->most <= 2 && opened->times <= 41); // Each one once, not for every file.
    CHECK(find(light, "title 7/deeper/main")->readAll() == sample::pattern("", 5007, 7)->readAll() && find(light, "title 7/main")->size() == 5007);
    CHECK(!find(light, "title 7/nothing"));

    CopyOptions options;
    options.tar = true;
    options.verify = true;
    Job job;
    CopyResult result = copyTo(tree, card, options, job);
    CHECK(result.path == card + "/System.tar" && result.files == 1 && job.problems().empty() && textOf(card + "/System.tar").size() == tar->size());
    CHECK(textOf(card + "/System.tar.sha256").size() == 64 + 2 + 11 && !std::ifstream(card + "/System.tar.PROBLEMS.txt"));
    // Files stay files.
    CHECK(copyTo(Node::text("one.txt", "one"), card, options, job).path == card + "/one.txt" && textOf(card + "/one.txt") == "one");

    // Problems while listing and while reading are both told, and everything else is there.
    titles.push_back(Node::folder("locked", []() -> Nodes { throw Error("In use"); }, false));
    titles.push_back(Node::folder("odd", Nodes { sample::broken("broken", 3000), Node::text("fine", "fine") }));
    Job second;
    result = copyTo(Node::folder("System", titles), card, options, second);
    const std::string told = textOf(card + "/System.tar.PROBLEMS.txt");
    CHECK(second.problems().size() == 2 && told.find("locked/: In use") != std::string::npos && told.find("odd/broken: Broken") != std::string::npos);
    CHECK(textOf(card + "/System.tar").size() > tar->size());
    // Nothing at all: the dump before stays.
    for (const auto& nothing : { Node::folder("System", []() -> Nodes { throw Error("In use"); }, false), Node::folder("System", Nodes { titles[40] }) }) {
        std::string error;
        try {
            Job third;
            copyTo(nothing, card, options, third);
        } catch (const Error& problem) {
            error = problem.what();
        }
        CHECK(error.find("In use") != std::string::npos && textOf(card + "/System.tar").size() > tar->size());
    }
    // Nothing unfinished stays, and stopping leaves the dump before alone.
    struct stat info;
    CHECK(stat((card + "/System.tar.part").c_str(), &info));
    Job stopped;
    stopped.cancel = true;
    bool ended = false;
    try {
        copyTo(tree, card, options, stopped);
    } catch (const Cancelled&) {
        ended = true;
    }
    CHECK(ended && textOf(card + "/System.tar").size() > tar->size());
}

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    const std::string card = argv[1];
    removeAll(card);
    makeFolders(card);
    singles(card);
    archives();
    packed();
    tars(card);
    std::printf(failed ? "%d checks FAILED\n" : "Sounds: all good\n", failed);
    return failed != 0;
}
