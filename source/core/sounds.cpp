// SPDX-License-Identifier: GPL-3.0-or-later
//
// The archives are described at https://github.com/Kinnay/Nintendo-File-Formats/wiki.
//
// The sounds are found by the headers that they begin with, wherever in a file these are. What the
// archive says about them is used for their names only. So sounds come out of archives of a newer
// kind, too, just without names.
#include "sounds.hpp"

#include "packed.hpp"
#include "wave.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

namespace yadt {

namespace {

constexpr u64 MostInMemory = 0x6000000; ///< No archive for sound effects is nearly as large.

std::string lower(std::string text)
{
    for (char& c : text)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return text;
}

std::string nameWithoutEnd(const std::string& path)
{
    const std::string name = path.substr(path.rfind('/') + 1);
    const std::size_t dot = name.find('.', 1);
    return name.substr(0, dot);
}

std::string endOf(const std::string& path)
{
    const std::size_t dot = path.rfind('.');
    return dot == std::string::npos || path.find('/', dot) != std::string::npos ? "" : lower(path.substr(dot + 1));
}

/// Whether the name says that a file is about sound.
bool namedLikeSound(const std::string& path)
{
    static const std::set<std::string> ends = { "bfsar", "bars", "bfwar", "bfgrp", "bfwav", "bwav", "bfstm", "bfstp", "bfbnk", "bfwsd", "bfseq", "wav", "ogg", "opus", "lopus",
        "mp3", "m4a", "aac", "flac", "adpcm", "bnk", "wem", "acb", "awb", "fsb", "snd", "pcm" };
    const std::string all = lower(path);
    if (ends.count(endOf(all)))
        return true;
    for (const char* folder : { "sound/", "sounds/", "audio/", "snd/", "sfx/", "se/", "bgm/" })
        if (all.find("/" + std::string(folder)) != std::string::npos || !all.compare(0, std::strlen(folder), folder))
            return true;
    return false;
}

/// Music that every player knows.
bool playable(const Bytes& start, const std::string& path)
{
    const auto is = [&start](std::size_t at, const char* text) { return start.size() >= at + 4 && !std::memcmp(&start[at], text, 4); };
    if ((is(0, "RIFF") && is(8, "WAVE")) || is(0, "OggS") || is(0, "fLaC") || (start.size() >= 3 && !std::memcmp(start.data(), "ID3", 3)))
        return true;
    const std::string end = endOf(path);
    return (end == "mp3" || end == "aac") && start.size() >= 2 && start[0] == 0xff && start[1] >= 0xe0;
}

/// Files that can have sounds in them, by their first four letters.
bool isArchive(const Bytes& start)
{
    static const std::set<std::string> kinds = { "FSAR", "FWAR", "FGRP", "BARS", "FWAV", "BWAV", "FSTM" };
    return start.size() >= 4 && kinds.count(std::string(start.begin(), start.begin() + 4));
}

/// Names for sounds, by where they begin.
using Names = std::multimap<u64, std::string>;

/// The parts of an archive for a BFSAR, all of which have the same general layout.
class Parts {
public:
    explicit Parts(const Bytes& data) : data_(data) {}
    template <typename T>
    T get(u64 at) const
    {
        if (at > data_.size() || data_.size() - at < sizeof(T))
            throw Error("The sound archive is damaged");
        return getLe<T>(&data_[at]);
    }
    bool is(u64 at, const char* text) const { return at <= data_.size() && data_.size() - at >= 4 && !std::memcmp(&data_[at], text, 4); }
    std::string text(u64 at) const
    {
        std::string text;
        for (char c; text.size() < 200 && (c = static_cast<char>(get<u8>(at + text.size())));)
            text += c;
        return text;
    }
    /// A block of the file that begins at `file`; 0 if it has none with this number.
    u64 block(u64 file, u16 id) const
    {
        for (u32 i = 0, count = get<u16>(file + 0x10); i < count; i++)
            if (get<u16>(file + 0x14 + i * 12) == id)
                return file + get<u32>(file + 0x18 + i * 12);
        return 0;
    }
    /// Where a reference leads that counts from `base`.
    u64 follow(u64 base, u64 reference) const { return base + get<u32>(reference + 4); }
    /// The entries of a table of references.
    std::vector<u64> table(u64 at) const
    {
        const u32 count = get<u32>(at);
        if (count > data_.size() / 8)
            throw Error("The sound archive is damaged");
        std::vector<u64> entries;
        for (u32 i = 0; i < count; i++)
            entries.push_back(follow(at, at + 4 + i * 8));
        return entries;
    }

private:
    const Bytes& data_;
};

/// Names every sound of a BFSAR whose name leads to a wave: sound -> its file (BFWSD) -> its notes ->
/// a number in an archive of waves (BFWAR).
void nameBfsar(const Bytes& data, Names& names)
{
    const Parts in(data);
    const u64 strings = in.block(0, 0x2000), info = in.block(0, 0x2001), fileBlock = in.block(0, 0x2002);
    if (!info || !fileBlock)
        return;

    std::vector<std::string> texts;
    if (strings) {
        const u64 table = in.follow(strings + 8, strings + 8);
        for (u32 i = 0, count = in.get<u32>(table); i < count; i++)
            texts.push_back(in.text(in.follow(table, table + 4 + i * 12ULL)));
    }
    const auto nameAt = [&](u64 flags) -> std::string { // The name is the first of the optional fields after the flags.
        const u32 index = in.get<u32>(flags) & 1 ? in.get<u32>(flags + 4) : ~0u;
        return index < texts.size() ? texts[index] : std::string();
    };
    const auto tableOf = [&](int number) { return in.table(in.follow(info + 8, info + 8 + number * 8)); };

    // Where each file is. Those without a place of their own are in a group, which is a file itself.
    std::vector<u64> files;
    for (const u64 entry : tableOf(6)) {
        const u64 place = in.follow(entry, entry);
        const bool here = in.get<u16>(entry) == 0x220c && in.get<u32>(place + 4) != 0xffffffff;
        files.push_back(here ? in.follow(fileBlock + 8, place) : 0);
    }
    for (std::size_t i = 0; i < files.size(); i++) {
        const u64 group = files[i];
        if (!group || !in.is(group, "FGRP"))
            continue;
        const u64 groupInfo = in.block(group, 0x7800), groupFiles = in.block(group, 0x7801);
        if (!groupInfo || !groupFiles)
            continue;
        for (const u64 entry : in.table(groupInfo + 8)) {
            const u32 index = in.get<u32>(entry);
            if (index < files.size() && !files[index] && in.get<u32>(entry + 8) != 0xffffffff)
                files[index] = in.follow(groupFiles + 8, entry + 4);
        }
    }
    const auto fileAt = [&](u32 index) { return index < files.size() ? files[index] : 0; };

    std::vector<std::vector<u64>> waves; // Of each archive of waves.
    Names numbered;
    for (const u64 entry : tableOf(3)) {
        waves.emplace_back();
        const u64 archive = fileAt(in.get<u32>(entry));
        if (!archive || !in.is(archive, "FWAR"))
            continue;
        const u64 list = in.block(archive, 0x6800), content = in.block(archive, 0x6801);
        if (!list || !content)
            continue;
        const std::string name = nameAt(entry + 8);
        for (u32 i = 0, count = in.get<u32>(list + 8); i < count; i++) {
            waves.back().push_back(in.follow(content + 8, list + 0x0c + i * 12ULL));
            char number[16];
            std::snprintf(number, sizeof(number), " %03u", static_cast<unsigned>(i + 1));
            if (!name.empty())
                numbered.emplace(waves.back().back(), name + number);
        }
    }

    for (const u64 entry : tableOf(0)) {
        const std::string name = nameAt(entry + 0x14);
        const u64 file = fileAt(in.get<u32>(entry));
        if (name.empty() || in.get<u16>(entry + 0x0c) != 0x2202 || !file || !in.is(file, "FWSD"))
            continue;
        const u64 list = in.block(file, 0x6800);
        if (!list)
            continue;
        const std::vector<u64> sounds = in.table(in.follow(list + 8, list + 0x10));
        const u32 index = in.get<u32>(in.follow(entry, entry + 0x0c));
        if (index >= sounds.size())
            continue;
        const u64 ids = in.follow(list + 8, list + 8);
        std::set<u64> known;
        for (const u64 note : in.table(in.follow(sounds[index], sounds[index] + 0x10))) {
            const u32 wave = in.get<u32>(note);
            if (wave >= in.get<u32>(ids))
                continue;
            const u32 archive = in.get<u32>(ids + 4 + wave * 8ULL) & 0xffffff, number = in.get<u32>(ids + 8 + wave * 8ULL);
            if (archive < waves.size() && number < waves[archive].size() && known.insert(waves[archive][number]).second)
                names.emplace(waves[archive][number], name);
        }
    }
    for (const auto& one : numbered)
        if (!names.count(one.first))
            names.insert(one);
}

/// The CRC-32 that everybody uses.
u32 crcOf(const char* text, std::size_t size)
{
    u32 crc = ~0u;
    for (std::size_t i = 0; i < size; i++) {
        crc ^= static_cast<u8>(text[i]);
        for (int bit = 0; bit < 8; bit++)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320 : 0);
    }
    return ~crc;
}

/// Names the sounds of a BARS. Where the name is differs between versions, but each has its checksum.
void nameBars(const Bytes& data, Names& names)
{
    const Parts in(data);
    const u32 count = in.get<u32>(0x0c);
    for (u64 i = 0; i < count; i++) {
        const u32 sum = in.get<u32>(0x10 + i * 4);
        const u64 pair = 0x10 + count * 4ULL + i * 8, about = in.get<u32>(pair), wave = in.get<u32>(pair + 4);
        if (wave >= data.size() || !in.is(about, "AMTA"))
            continue;
        const u64 end = std::min<u64>(data.size(), about + std::min<u32>(in.get<u32>(about + 8), 0x4000));
        for (u64 at = about + 0x10; at < end;) {
            u64 last = at;
            while (last < end && data[last] > ' ' && data[last] < 0x7f)
                last++;
            const char* text = reinterpret_cast<const char*>(&data[at]);
            // The byte before a name can look like a letter, too.
            for (u64 skip = 0; skip < 4 && at + skip < last; skip++)
                if (crcOf(text + skip, last - at - skip) == sum) {
                    names.emplace(wave, std::string(text + skip, last - at - skip));
                    last = end;
                }
            at = last + 1;
        }
    }
}

/// Makes names unique in a folder. The SD card takes "Ok" and "OK" for the same.
class UniqueNames {
public:
    std::string make(const std::string& name, const std::string& end)
    {
        std::string base = safeName(name, true);
        if (base.empty())
            base = "Sound";
        std::string unique = base + end;
        for (int i = 2; !used_.insert(lower(unique)).second; i++)
            unique = base + " (" + std::to_string(i) + ")" + end;
        return unique;
    }
private:
    std::set<std::string> used_;
};

struct Group {
    std::string name; ///< Of the archive; empty for sounds that are files of their own.
    Nodes sounds;
};

class Finder {
public:
    Finder(const Job& job, const std::function<void(const std::string&)>& problem) : job_(job), problem_(problem) {}

    void folder(const NodePtr& node, const std::string& path)
    {
        Nodes children;
        try {
            children = node->children();
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) {
            if (path.empty())
                throw;
            problem_(path + ": " + error.what());
        }
        for (const auto& child : children) {
            job_.check();
            const std::string inside = (path.empty() ? "" : path + "/") + child->name();
            if (child->isFolder()) {
                folder(child, inside);
                continue;
            }
            note_.clear();
            const std::size_t before = found.count;
            bool sound = false;
            try {
                sound = file(child, inside, 0);
            } catch (const Cancelled&) {
                throw;
            } catch (const Error& error) {
                sound = namedLikeSound(inside);
                if (sound)
                    problem_(inside + ": " + error.what());
            }
            if (!sound && found.count == before)
                continue;
            found.notes.push_back(inside + ": " + (note_.empty() ? "unknown format" : note_) + ", " + std::to_string(found.count - before)
                + (found.count - before == 1 ? " sound" : " sounds"));
            originals_.emplace_back(inside, child);
        }
    }

    FoundSounds take()
    {
        const auto archives = std::count_if(groups_.begin(), groups_.end(), [](const Group& group) { return !group.name.empty(); });
        UniqueNames folders, files;
        for (auto& group : groups_) {
            if (!group.name.empty() && archives > 1) {
                found.sounds.push_back(Node::folder(folders.make(group.name, ""), std::move(group.sounds)));
                continue;
            }
            for (const auto& sound : group.sounds) {
                const std::string& name = sound->name();
                const std::size_t dot = std::min(name.rfind('.'), name.size());
                found.sounds.push_back(Node::renamed(sound, files.make(name.substr(0, dot), name.substr(dot))));
            }
        }
        found.originals = tree(originals_, 0);
        return std::move(found);
    }

    FoundSounds found;

private:
    using Placed = std::vector<std::pair<std::string, NodePtr>>;

    /// Puts files with paths into folders again. All of them agree in the first `skip` letters.
    static Nodes tree(const Placed& files, std::size_t skip)
    {
        Nodes nodes;
        std::vector<std::pair<std::string, Placed>> folders;
        for (const auto& file : files) {
            const std::size_t slash = file.first.find('/', skip);
            if (slash == std::string::npos) {
                nodes.push_back(file.second);
                continue;
            }
            const std::string name = file.first.substr(skip, slash - skip);
            if (folders.empty() || folders.back().first != name)
                folders.emplace_back(name, Placed());
            folders.back().second.push_back(file);
        }
        for (const auto& folder : folders)
            nodes.push_back(Node::folder(folder.first, tree(folder.second, skip + folder.first.size() + 1)));
        return nodes;
    }

    void add(NodePtr sound)
    {
        if (groups_.empty() || !groups_.back().name.empty())
            groups_.emplace_back();
        groups_.back().sounds.push_back(std::move(sound));
        found.count++;
    }

    void noteKind(const std::string& kind) { note_ += (note_.empty() ? "" : " with ") + kind; }

    /// Returns whether the file is about sound, whether or not YADT finds any in it.
    bool file(const NodePtr& node, const std::string& path, int depth)
    {
        const Bytes start = startOf(node, 0x20);
        if (playable(start, path)) {
            noteKind(endOf(path).empty() ? "plain music" : endOf(path));
            add(node);
            return true;
        }
        if (isPacked(start) && depth < 3)
            return packed(node, path, depth);
        if (start.size() >= 4 && !std::memcmp(start.data(), "SARC", 4) && depth < 3) {
            const std::string note = note_ + (note_.empty() ? "" : " with ") + "SARC";
            bool any = false;
            for (const auto& child : openSarc(node)) {
                job_.check();
                note_ = note;
                any |= file(child, path + "/" + child->name(), depth + 1);
            }
            return any;
        }
        if (!isArchive(start)) {
            if (!namedLikeSound(path))
                return false;
            if (node->size() > MostInMemory)
                return true;
        }
        archive(node, path); // Even in an unknown format, there can be sounds that YADT knows.
        return true;
    }

    /// Pictures and layouts are packed in the same way, so this unpacks no more than it needs to tell.
    bool packed(const NodePtr& node, const std::string& path, int depth)
    {
        const bool named = namedLikeSound(path);
        Bytes start;
        try {
            start = unpack(node, MostInMemory, 0x20);
            if (start.size() >= 0x14 && !std::memcmp(start.data(), "SARC", 4) && !named) {
                const u64 names = getLe<u32>(&start[0x0c]);
                start = unpack(node, MostInMemory, std::min<u64>(names, 0x100000));
                bool any = false;
                std::string text;
                for (const u8 c : start) {
                    if (c) {
                        text += static_cast<char>(c);
                        continue;
                    }
                    any |= text.size() > 4 && namedLikeSound(text);
                    text.clear();
                }
                if (!any)
                    return false;
            } else if (!named && !isArchive(start))
                return false;
        } catch (const Cancelled&) {
            throw;
        } catch (const Error&) { // Such as one that needs a dictionary.
            if (!named)
                return false;
            throw;
        }
        noteKind("packed");
        return file(Node::data(node->name(), unpack(node, MostInMemory)), path, depth + 1);
    }

    void archive(const NodePtr& node, const std::string& path)
    {
        const Bytes start = startOf(node, 0x10000);
        const std::string kind(start.begin(), start.begin() + std::min<std::size_t>(4, start.size()));
        const bool alone = kind == "FWAV" || kind == "BWAV" || kind == "FSTM"; // Can be long music.
        const Bytes data = alone ? start : node->readAll(MostInMemory);

        std::vector<std::pair<u64, Wave>> waves;
        for (u64 at = 0; at + 0x20 <= data.size(); at += 4) {
            const u8* here = &data[at];
            if (here[0] != 'F' && here[0] != 'B')
                continue;
            if (std::memcmp(here, "FWAV", 4) && std::memcmp(here, "BWAV", 4) && std::memcmp(here, "FSTM", 4))
                continue;
            Wave wave;
            if (!readWave(data, at, node->size(), wave))
                continue;
            waves.emplace_back(at, wave);
            if (alone)
                break;
            if (wave.end >= at + 0x20)
                at = wave.end / 4 * 4 - 4;
        }
        Names names;
        std::string version;
        try {
            if (kind == "FSAR")
                nameBfsar(data, names);
            else if (kind == "BARS")
                nameBars(data, names);
        } catch (const Error&) { // The sounds are there without them.
            version = " (without names)";
        }
        if (data.size() >= 12 && kind == "FSAR")
            version = " " + std::to_string(data[10]) + "." + std::to_string(data[9]) + "." + std::to_string(data[8]) + version;
        noteKind((isArchive(data) ? (kind[0] == 'F' ? "B" : "") + kind : "unknown format") + version);

        Group group;
        group.name = alone ? "" : nameWithoutEnd(path);
        UniqueNames unique;
        std::map<std::string, std::size_t> kinds;
        for (std::size_t i = 0; i < waves.size(); i++) {
            const auto& [at, wave] = waves[i];
            kinds[(alone ? "" : wave.format + " ") + describe(wave)]++;
            const u64 next = wave.end ? wave.end : i + 1 < waves.size() ? waves[i + 1].first : node->size();
            std::vector<std::string> called;
            for (auto [name, last] = names.equal_range(at); name != last; ++name)
                called.push_back(name->second);
            if (called.empty()) {
                char number[24];
                std::snprintf(number, sizeof(number), "Sound %03u", static_cast<unsigned>(i + 1));
                called.push_back(alone ? nameWithoutEnd(path) : number);
            }
            for (auto& name : called) {
                if (wave.beginning)
                    name += " (only the beginning)";
                if (wave.codec != Wave::Codec::Unknown)
                    group.sounds.push_back(wavOf(unique.make(name, ".wav"), node, wave));
                else {
                    std::string end = "." + lower(wave.format);
                    group.sounds.push_back(Node::file(unique.make(name, end), next - at,
                        [node, start = at, size = next - at] { return partOf(std::make_shared<SharedReader>(node->open()), start, size); }));
                    found.unread++;
                }
                found.count++;
            }
        }
        for (const auto& one : kinds)
            note_ += (one == *kinds.begin() ? ": " : ", ") + std::to_string(one.second) + " x " + one.first;
        if (group.sounds.empty())
            return;
        if (alone && !groups_.empty() && groups_.back().name.empty())
            groups_.back().sounds.insert(groups_.back().sounds.end(), group.sounds.begin(), group.sounds.end());
        else
            groups_.push_back(std::move(group));
    }

    static std::string describe(const Wave& wave)
    {
        const char* const names[] = { "PCM 8 bit", "PCM 16 bit", "ADPCM" };
        return wave.codec == Wave::Codec::Unknown ? "codec " + std::to_string(wave.codecNumber) + " (not known to YADT)" : names[static_cast<int>(wave.codec)];
    }

    const Job& job_;
    const std::function<void(const std::string&)>& problem_;
    std::string note_;
    std::vector<Group> groups_;
    Placed originals_;
};

} // namespace

FoundSounds findSounds(const NodePtr& folder, const Job& job, const std::function<void(const std::string&)>& problem)
{
    Finder finder(job, problem);
    finder.folder(folder, "");
    return finder.take();
}

} // namespace yadt
