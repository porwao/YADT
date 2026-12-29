// SPDX-License-Identifier: GPL-3.0-or-later
// Made-up data that looks like a game's.
#pragma once

#include "../source/core/archive.hpp"
#include "../source/core/game.hpp"
#include "../source/core/nacp.hpp"
#include "../source/core/sha256.hpp"

#include <map>

namespace sample {

using namespace yadt;

/// Bytes that depend on their place, so that a mix-up shows.
class Pattern : public Reader {
public:
    explicit Pattern(u64 seed) : seed_(seed) {}
    void read(u64 offset, void* data, std::size_t size) override
    {
        u8* p = static_cast<u8*>(data);
        for (std::size_t i = 0; i < size; i++) {
            const u64 at = offset + i;
            if (i == 0 || at % 8 == 0)
                word_ = mix(at / 8 + seed_);
            p[i] = word_ >> (8 * (at % 8));
        }
    }
private:
    static u64 mix(u64 x)
    {
        x += 0x9e3779b97f4a7c15;
        x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9;
        x = (x ^ x >> 27) * 0x94d049bb133111eb;
        return x ^ x >> 31;
    }
    u64 seed_, word_ = 0;
};
inline NodePtr pattern(std::string name, u64 size, u64 seed)
{
    return Node::file(std::move(name), size, [seed] { return std::make_unique<Pattern>(seed); });
}
class Broken : public Reader {
public:
    void read(u64, void*, std::size_t) override { throw Error("Broken on purpose", 0x7d802); }
};
inline NodePtr broken(std::string name, u64 size)
{
    return Node::file(std::move(name), size, [] { return std::make_unique<Broken>(); });
}

/// Builds a RomFS the way the console's tools do.
class RomfsBuilder {
public:
    NodePtr build(std::string name, const NodePtr& folder)
    {
        folders_.clear();
        files_.clear();
        data_ = std::make_shared<Image>();
        addFolder(folder, "", 0);
        const auto image = std::make_shared<Image>();
        const u64 hash = 4, folderHash = 0x200 + data_->size();
        Bytes header;
        for (const u64 value : { u64(0x50), folderHash, hash, folderHash + hash, u64(folders_.size()), folderHash + hash + folders_.size(), hash,
                 folderHash + 2 * hash + folders_.size(), u64(files_.size()), u64(0x200) })
            appendLe<u64>(header, value);
        header.resize(0x200);
        image->bytes(header);
        image->file(Image::node("data", data_));
        image->bytes(Bytes(4, 0xff));
        image->bytes(folders_);
        image->bytes(Bytes(4, 0xff));
        image->bytes(files_);
        return Image::node(std::move(name), image);
    }
private:
    static constexpr u32 None = 0xffffffff;
    u32 addFolder(const NodePtr& folder, const std::string& name, u32 parent)
    {
        const u32 at = folders_.size();
        for (const u32 value : { parent, None, None, None, None, u32(name.size()) })
            appendLe<u32>(folders_, value);
        folders_.insert(folders_.end(), name.begin(), name.end());
        folders_.resize(alignUp(folders_.size(), 4));
        u32 lastFolder = None, lastFile = None;
        for (const auto& child : folder->children()) {
            if (child->isFolder()) {
                const u32 made = addFolder(child, child->name(), at);
                putLe<u32>(lastFolder == None ? &folders_[at + 8] : &folders_[lastFolder + 4], made);
                lastFolder = made;
            } else {
                const u32 made = files_.size();
                appendLe<u32>(files_, at);
                appendLe<u32>(files_, None);
                data_->zeros(alignUp(data_->size(), 16) - data_->size());
                appendLe<u64>(files_, data_->size());
                appendLe<u64>(files_, child->size());
                appendLe<u32>(files_, None);
                appendLe<u32>(files_, child->name().size());
                files_.insert(files_.end(), child->name().begin(), child->name().end());
                files_.resize(alignUp(files_.size(), 4));
                data_->file(child);
                putLe<u32>(lastFile == None ? &folders_[at + 12] : &files_[lastFile + 4], made);
                lastFile = made;
            }
        }
        return at;
    }
    Bytes folders_, files_;
    std::shared_ptr<Image> data_;
};

inline NodePtr romfsTree(u64 seed)
{
    Nodes many;
    for (int i = 0; i < 300; i++)
        many.push_back(pattern("item_" + std::to_string(i) + ".bin", i * 37 % 5000, seed + i));
    return Node::folder("romfs", Nodes {
        Node::folder("empty_folder", Nodes()),
        Node::folder("many", many),
        Node::folder("Text", Nodes {
            Node::text("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt", "Japanese name\n"),
            Node::text(std::string(180, 'n') + ".txt", "Long name\n"),
        }),
        Node::text("empty.txt", ""),
        Node::text("same_a.txt", std::string(100000, 'A')),
        Node::text("same_b.txt", std::string(100000, 'A')),
        pattern("large.bin", 9000001, seed + 1000),
    });
}

inline Bytes nacp(const std::string& name, const std::string& version)
{
    Bytes data(NacpSize);
    std::memcpy(&data[0], name.data(), name.size());
    std::memcpy(&data[0x200], "Maker", 5);
    std::memcpy(&data[2 * 0x300], "\xe3\x82\xab\xe3\x83\xbc", 6);
    std::memcpy(&data[0x3060], version.data(), version.size());
    return data;
}

inline GameContent game()
{
    GameContent game;
    game.id = 0x0400123412340000;
    game.version = 65536;
    game.name = "Caf\xc3\xa9 Racers: Deluxe";
    game.displayVersion = "1.1.0";
    for (int i = 0; i < 2; i++) {
        Program program;
        program.id = i ? 0x0400123412340000 : 0x0100123412340000;
        program.folder = i ? "game_switch2" : "game_switch1";
        program.label = i ? "Switch 2 version" : "Switch 1 version";
        program.source = "base game with update v65536";
        Bytes main(0x200);
        std::memcpy(main.data(), "NSO0", 4);
        for (int k = 0; k < 20; k++)
            main[0x40 + k] = 0xa0 + k;
        program.exefs = Node::folder("exefs", Nodes { Node::data("main", main), pattern("rtld", 5000, 3 + i), Node::text("main.npdm", "META") });
        program.romfs = RomfsBuilder().build("romfs.bin", romfsTree(i * 5000));
        program.control = { Node::data("control.nacp", nacp("Caf\xc3\xa9 Racers: Deluxe", "1.1.0")), pattern("icon_AmericanEnglish.dat", 40000, 8),
            pattern("icon_Japanese.dat", 41000, 9) };
        game.programs.push_back(program);
    }
    AddOn addOn;
    addOn.id = 0x0400123412341001;
    addOn.name = "Caf\xc3\xa9 Racers: Deluxe add-on 1";
    addOn.source = "add-on v0";
    addOn.romfs = RomfsBuilder().build("romfs.bin", Node::folder("romfs", Nodes { pattern("extra.bin", 70000, 77) }));
    game.addOns.push_back(addOn);
    return game;
}

/// An update made of random files, with names that match their content.
struct Update {
    Nodes files;      ///< As in an NSP.
    std::string name; ///< Of the file.
};
inline Bytes nca(u64 size, u64 seed)
{
    Bytes data(size);
    Pattern(seed).read(0, data.data(), size);
    std::memcpy(&data[0x200], "NHR0", 4);
    return data;
}

} // namespace sample
