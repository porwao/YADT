// SPDX-License-Identifier: GPL-3.0-or-later
#include "look.hpp"

#include "packed.hpp"
#include "sounds.hpp"
#include "wave.hpp"

#include <algorithm>
#include <map>
#include <new>
#include <zstd.h>

namespace yadt {

namespace {

constexpr u64 MostUnpacked = 0x20000000; ///< It has to fit into memory.
constexpr u64 MostToSearch = 0x40000000;
constexpr std::size_t StartSize = 0x40;

bool is(const Bytes& start, std::size_t at, const char* text) { return start.size() >= at + 4 && !std::memcmp(&start[at], text, 4); }

/// A file without the end that only says how it is packed.
std::string nameInside(const std::string& name)
{
    for (const char* end : { ".zs", ".zst", ".zstd", ".szs", ".yaz0" }) {
        const std::size_t size = std::strlen(end);
        if (name.size() > size && !name.compare(name.size() - size, size, end))
            return name.substr(0, name.size() - size);
    }
    return name;
}

/// Archives have no folders, only names with slashes. This makes folders of them.
NodePtr treeOf(std::string name, const Nodes& files)
{
    struct Folder {
        Nodes files;
        std::map<std::string, Folder> folders;
        Nodes nodes() const
        {
            Nodes all = files;
            for (const auto& one : folders)
                all.push_back(Node::folder(one.first, one.second.nodes()));
            return all;
        }
    };
    Folder top;
    for (const auto& file : files) {
        Folder* in = &top;
        std::string path = file->name();
        for (std::size_t slash; (slash = path.find('/')) != std::string::npos; path.erase(0, slash + 1))
            if (slash)
                in = &in->folders[path.substr(0, slash)];
        in->files.push_back(path == file->name() ? file : Node::renamed(file, path.empty() ? "No name" : path));
    }
    return Node::folder(std::move(name), top.nodes());
}

/// The dictionary with this number. Since Tears of the Kingdom, games have them in one place.
Bytes findDictionary(const Nodes& above, u32 number)
{
    for (auto folder = above.rbegin(); folder != above.rend(); ++folder) {
        const NodePtr pack = childOf(*folder, "Pack"), all = pack && pack->isFolder() ? childOf(pack, "ZsDic.pack.zs") : nullptr;
        if (!all || all->isFolder())
            continue;
        for (const auto& file : openSarc(Node::data("", unpack(all, 0x8000000)))) {
            Bytes dictionary = file->readAll();
            if (ZSTD_getDictID_fromDict(dictionary.data(), dictionary.size()) == number)
                return dictionary;
        }
    }
    throw Error("It is packed with a dictionary of its game, and YADT did not find that. It has to be opened in the game's romfs folder.");
}

std::string aboutWave(const Wave& wave)
{
    static const char* const codecs[] = { "PCM 8 bit", "PCM 16 bit", "ADPCM", "unknown" };
    return wave.format + ", " + codecs[static_cast<int>(wave.codec)];
}

Look open(const NodePtr& file, const Nodes& above, const Job& job, int depth)
{
    Look look;
    const Bytes start = startOf(file, StartSize);
    if (isPacked(start) && depth < 4) {
        const u32 dictionary = dictionaryFor(start);
        const NodePtr inside = Node::data(nameInside(file->name()), unpack(file, MostUnpacked, ~0ULL, dictionary ? findDictionary(above, dictionary) : Bytes()));
        job.check();
        look = open(inside, above, job, depth + 1);
        if (look.kind == Look::Kind::Unknown) { // At least it can be saved unpacked.
            look.kind = Look::Kind::Folder;
            look.content = Node::folder(file->name(), Nodes { inside });
            look.about.clear();
        }
        return look;
    }
    if (is(start, 0, "SARC")) {
        look.kind = Look::Kind::Folder;
        look.content = treeOf(file->name(), openSarc(file));
        return look;
    }
    if (isBntx(start)) {
        look.textures = readBntx(file);
        look.kind = look.textures.empty() ? Look::Kind::Unknown : Look::Kind::Textures;
        look.about = "There are no textures in it.";
        return look;
    }
    if (isPicture(start)) {
        look.kind = Look::Kind::Picture;
        look.content = file;
        return look;
    }
    if (is(start, 0, "RIFF") && is(start, 8, "WAVE")) {
        look.kind = Look::Kind::Sound;
        look.content = file;
        look.about = "WAV";
        return look;
    }
    if (is(start, 0, "FWAV") || is(start, 0, "BWAV") || is(start, 0, "FSTM")) {
        Wave wave;
        if (!readWave(startOf(file, 0x20000), 0, file->size(), wave))
            throw Error("The sound is damaged");
        if (wave.codec == Wave::Codec::Unknown) {
            look.about = "It is a sound in a form that YADT does not know: " + wave.format + " with codec " + std::to_string(wave.codecNumber) + ".";
            return look;
        }
        look.kind = Look::Kind::Sound;
        const std::string name = file->name(), end = name.substr(std::min(name.rfind('.'), name.size()));
        look.content = wavOf(name.substr(0, name.size() - end.size()) + ".wav", file, wave);
        look.about = aboutWave(wave) + (wave.beginning ? ", only the beginning: the rest is in a file of its own" : "");
        return look;
    }
    if (is(start, 0, "FSAR") || is(start, 0, "FWAR") || is(start, 0, "FGRP") || is(start, 0, "BARS")) {
        std::string problem;
        Nodes sounds = findSounds(Node::folder("", Nodes { file }), job, [&problem](const std::string& text) { problem = text; }).sounds;
        look.about = problem.empty() ? "There are no sounds in it." : problem;
        if (sounds.empty())
            return look;
        if (sounds.size() == 1 && sounds[0]->isFolder())
            sounds = sounds[0]->children();
        look.kind = Look::Kind::Folder;
        look.content = Node::folder(file->name(), std::move(sounds));
        return look;
    }
    // Models, fonts and effects have their textures in them, in several versions of their formats. So
    // this looks for the textures themselves.
    if (file->size() > MostToSearch) {
        look.about = "It is too large to look for textures in it.";
        return look;
    }
    look.textures = findTextures(file, job);
    if (!look.textures.empty())
        look.kind = Look::Kind::Textures;
    else if (is(start, 0, "FRES"))
        look.about = "It is a file for models or animations, without textures in it. YADT cannot show models yet.";
    return look;
}

} // namespace

Look lookInto(const NodePtr& file, const Nodes& above, const Job& job)
{
    try {
        return open(file, above, job, 0);
    } catch (const std::bad_alloc&) {
        throw Error("The console does not have enough memory for this file");
    }
}

u64 saveTextures(const std::vector<Texture>& textures, const std::string& folder, CopyOptions options, Job& job)
{
    options.checksums = options.tar = false; // A file with a checksum for every picture would only be in the way.
    job.filesTotal = textures.size();
    for (const auto& texture : textures)
        job.total += texture.size;
    u64 saved = 0;
    for (const auto& texture : textures) {
        job.check();
        job.say(texture.name);
        std::string problem;
        try {
            const NodePtr png = pngOf(texture, job);
            Job one; // Its numbers are of no interest: it is over in a moment.
            copyTo(png, folder, options, one);
            saved++;
        } catch (const Cancelled&) {
            throw;
        } catch (const std::bad_alloc&) {
            problem = "The console does not have enough memory for it";
        } catch (const std::exception& error) {
            problem = error.what();
        }
        if (!problem.empty())
            job.problem(texture.name + ": " + problem);
        job.done += texture.size;
        job.filesDone++;
    }
    if (!saved && !job.problems().empty())
        throw Error("None of the textures could be read. " + job.problems().back());
    return saved;
}

} // namespace yadt
