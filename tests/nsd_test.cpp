// SPDX-License-Identifier: GPL-3.0-or-later
//
// Writes made-up games as NSD, and reads them with the format's own library.
//
//   nsd_test <folder>     used as a made-up SD card
#include "sample.hpp"

#include "../lib/nsd/lib/nsd.h"
#include "../source/core/nsd_file.hpp"
#include "../source/core/output.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

using namespace yadt;

static int failed = 0;
#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            failed++;                                                        \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);       \
        }                                                                    \
    } while (0)

static std::string contentOf(const std::string& path)
{
    std::stringstream text;
    text << std::ifstream(path, std::ios::binary).rdbuf();
    return text.str();
}
static bool exists(const std::string& path)
{
    struct stat info;
    return !stat(path.c_str(), &info);
}

/// What the text of an Error says, or "" when there is none.
template <typename F>
static std::string errorOf(F run)
{
    try {
        run();
    } catch (const Error& error) {
        return error.what();
    }
    return "";
}

constexpr u64 Game = 0x0400123412340000;

/// Puts a title together, with its list of contents.
class TitleMaker {
public:
    TitleMaker(std::string label, u64 id, u32 version, u8 type, u64 updates = 0) : seed_(id + version), updates_(updates)
    {
        title.label = std::move(label);
        appendLe<u64>(list_, id);
        appendLe<u32>(list_, version);
        for (const u8 byte : { type, u8(1), u8(updates ? 8 : 0), u8(0) })
            list_.push_back(byte);
    }
    void add(u8 kind, u8 offset, std::vector<NsdPart> parts, bool there = true, s64 more = 5000)
    {
        NsdItem item;
        Bytes id(16);
        sample::Pattern(++seed_).read(0, id.data(), id.size());
        item.id = hex(id.data(), id.size());
        item.label = title.label + ", content " + std::to_string(title.items.size());
        for (const auto& part : parts) {
            item.size += part.romfs ? part.romfs->size() : 0;
            for (const auto& file : part.files)
                item.size += file->size();
        }
        item.size += item.size / 512 + more;
        item.raw = sample::pattern("raw", item.size, seed_);
        item.open = [parts] { return parts; };
        entries_.insert(entries_.end(), 0x20, 0);
        entries_.insert(entries_.end(), id.begin(), id.end());
        appendLe<u32>(entries_, item.size);
        for (const u8 byte : { u8(item.size >> 32), u8(0), kind, offset })
            entries_.push_back(byte);
        count_++;
        if (there)
            title.items.push_back(item);
    }
    NsdTitle finish()
    {
        appendLe<u16>(list_, count_);
        list_.resize(0x20);
        if (updates_)
            appendLe<u64>(list_, updates_);
        list_.insert(list_.end(), entries_.begin(), entries_.end());
        const Bytes raw = sample::nca(9000, seed_ + 99);
        const Hash hash = Sha256::of(raw.data(), raw.size());
        title.meta.id = hex(hash.data(), 16);
        title.meta.size = raw.size();
        title.meta.label = title.label + ", list";
        title.meta.raw = Node::data("raw", raw);
        title.meta.open = [list = Node::data("Application_0400123412340000.cnmt", list_)] { return std::vector<NsdPart> { { 0, nullptr, { list } } }; };
        return title;
    }
    NsdTitle title;
private:
    Bytes list_, entries_;
    u16 count_ = 0;
    u64 seed_, updates_;
};

static Nodes exefs(u8 build)
{
    Bytes main(0x20000, build);
    std::memcpy(main.data(), "NSO0", 4);
    return { Node::data("main", main), Node::text("main.npdm", "META"), sample::pattern("rtld", 5000, 3), sample::pattern("sdk", 300000, 4) };
}

static NodePtr romfs(bool updated)
{
    Nodes files = sample::romfsTree(1)->children();
    if (updated) { // Moves everything after it, and changes one file.
        files.insert(files.begin(), sample::pattern("added.bin", 123456, 55));
        files.push_back(Node::text("changed.txt", "New"));
    }
    return sample::RomfsBuilder().build("romfs.bin", Node::folder("romfs", files));
}
static NodePtr control(const std::string& version)
{
    return sample::RomfsBuilder().build("romfs.bin", Node::folder("control", Nodes { Node::data("control.nacp", sample::nacp("Racers", version)), sample::pattern("icon_Japanese.dat", 41000, 9) }));
}
static const Nodes logo = { sample::pattern("NintendoLogo.png", 6000, 20), sample::pattern("StartupMovie.gif", 9000, 21) };

static NsdTitle base(u8 build = 1, const NodePtr& data = romfs(false))
{
    TitleMaker maker("base game v0", Game, 0, NsdMeta_Application);
    maker.add(NsdContent_Program, 0, { { 1, data, {} }, { 0, nullptr, exefs(build) }, { 2, nullptr, logo } });
    maker.add(NsdContent_Control, 0, { { 0, control("1.0.0"), {} } });
    maker.add(NsdContent_LegalInformation, 0, { { 0, sample::RomfsBuilder().build("romfs.bin", Node::folder("legal", Nodes { Node::text("legal.html", "Text") })), {} } });
    return maker.finish();
}
static NsdTitle update()
{
    TitleMaker maker("update v65536", Game | 0x800, 65536, NsdMeta_Patch, Game);
    maker.add(NsdContent_Program, 0, { { 0, nullptr, exefs(2) }, { 1, romfs(true), {} } });
    maker.add(NsdContent_Control, 0, { { 0, control("1.1.0"), {} } });
    maker.add(NsdContent_DeltaFragment, 0, {}, false); // Such contents are only for installing.
    return maker.finish();
}
static NsdTitle addOn()
{
    TitleMaker maker("DLC 1 v0", Game + 0x1001, 0, NsdMeta_AddOnContent);
    maker.add(NsdContent_Data, 0, { { 0, sample::RomfsBuilder().build("romfs.bin", Node::folder("romfs", Nodes { sample::pattern("extra.bin", 70000, 77) })), {} } });
    return maker.finish();
}

static int readFile(void* file, uint64_t offset, void* out, size_t size)
{
    auto* in = static_cast<std::FILE*>(file);
    return std::fseek(in, offset, SEEK_SET) || std::fread(out, 1, size, in) != size;
}

/// Compares every part in the file with what went in.
static void compare(const std::string& path, const NsdGame& game, std::size_t titles)
{
    std::FILE* file = std::fopen(path.c_str(), "rb");
    CHECK(file);
    if (!file)
        return;
    Nsd nsd;
    char problem[256] = "";
    const int result = nsdOpen(&nsd, { readFile, file, contentOf(path).size() }, problem);
    if (result)
        std::printf("%s\n", problem);
    CHECK(!result && nsd.record_count == titles);
    if (!result) {
        CHECK(nsdIsClean(&nsd));
        std::size_t items = 0, patches = 0;
        for (const auto& title : game.titles)
            for (std::size_t i = 0; i <= title.items.size(); i++) {
                const NsdItem& item = i ? title.items[i - 1] : title.meta;
                NsdId id;
                CHECK(nsdIdParse(item.id.c_str(), &id));
                const NsdEntry* entry = nsdFind(&nsd, &id);
                if (!entry)
                    continue; // The base game that is left out.
                items++;
                CHECK(ncdIsClean(&entry->ncd) && entry->ncd.raw_size == item.size);
                Bytes prefix(NSD_PREFIX_SIZE), raw(NSD_PREFIX_SIZE);
                item.raw->open()->read(0, raw.data(), std::min<u64>(item.size, raw.size()));
                CHECK(!ncdReadPrefix(&entry->ncd, prefix.data()) && prefix == raw);
                const auto parts = item.open();
                CHECK(parts.size() == entry->ncd.section_count);
                for (const auto& part : parts)
                    for (u32 k = 0; k < entry->ncd.section_count; k++) {
                        const NcdSection& section = entry->ncd.sections[k];
                        if (section.index != part.index)
                            continue;
                        patches += section.kind == NsdKind_Patch;
                        const NodePtr& expected = part.romfs;
                        if (!expected) {
                            NsdPfs0 files;
                            CHECK(!nsdPfs0Open(&section.image, &files) && files.count == part.files.size());
                            for (u32 f = 0; f < files.count; f++) {
                                const auto original = std::find_if(part.files.begin(), part.files.end(), [&](const NodePtr& node) { return node->name() == files.files[f].name; });
                                Bytes data(files.files[f].size);
                                CHECK(!nsdRead(&section.image, files.files[f].offset, data.data(), data.size()));
                                CHECK(original != part.files.end() && (*original)->readAll() == data);
                            }
                            nsdPfs0Free(&files);
                            continue;
                        }
                        Bytes data(section.image.size);
                        CHECK(!nsdRead(&section.image, 0, data.data(), data.size()));
                        CHECK(expected->readAll(1 << 30) == data);
                        CHECK(isRomfs(expected));
                    }
            }
        CHECK(items == nsd.count);
        CHECK(patches == (titles == 3 ? 2 : 0)); // The data and the icons of the update.
        nsdClose(&nsd);
    }
    std::fclose(file);
}

static void wholeGame(const std::string& card)
{
    NsdGame game;
    game.fileName = nsdName("Caf\xc3\xa9 Racers: Deluxe", Game, "1.1.0");
    CHECK(game.fileName == "Cafe Racers - Deluxe [0400123412340000][v1.1.0].nsd");
    game.titles = { addOn(), update(), base() }; // In any order.
    std::string first;
    for (const int threads : { 1, 4 }) {
        Job job;
        NsdOptions options;
        options.threads = threads;
        options.verify = threads == 4;
        const NsdResult result = writeNsd(game, card, options, job);
        CHECK(result.path == card + "/" + game.fileName && !result.split && result.notes.empty());
        CHECK(job.done == job.total && job.total > 0 && job.filesDone == job.filesTotal && job.filesTotal == 9 && job.checked == job.toCheck);
        CHECK(!exists(result.path + ".part"));
        const std::string content = contentOf(result.path);
        CHECK(content.size() == result.size);
        CHECK(first.empty() || first == content); // The same for everybody.
        first = content;
        compare(result.path, game, 3);
    }
    // The update's data is there as the difference only.
    NsdGame old = game;
    old.titles = { base(), addOn() };
    old.fileName = "old.nsd";
    Job job;
    const NsdResult result = writeNsd(old, card, {}, job);
    CHECK(first.size() < result.size + 1500000);
    compare(result.path, old, 2);
}

static void refusals(const std::string& card)
{
    const auto refused = [&card](const std::string& name, std::vector<NsdTitle> titles) {
        NsdGame game;
        game.fileName = name + ".nsd";
        game.titles = std::move(titles);
        std::ofstream(card + "/" + game.fileName) << "earlier";
        Job job;
        const std::string error = errorOf([&] { writeNsd(game, card, {}, job); });
        CHECK(contentOf(card + "/" + game.fileName) == "earlier" && !exists(card + "/" + game.fileName + ".part"));
        return error;
    };
    const auto has = [](const std::string& text, const char* part) {
        const bool found = text.find(part) != std::string::npos;
        if (!found)
            std::printf("The error is: %s\n", text.c_str());
        return found;
    };
    NsdTitle lacking = base();
    lacking.items.pop_back();
    CHECK(has(refused("lacking", { lacking }), "does not have its file"));

    NsdTitle repacked = base();
    repacked.meta.raw = Node::data("raw", sample::nca(9000, 5));
    CHECK(has(refused("repacked", { repacked }), "not an original installation"));

    CHECK(has(refused("same", { base(2), update() }), "same program files"));

    NsdTitle unreadable = base();
    unreadable.items[1].open = []() -> std::vector<NsdPart> { throw Error("Cannot open the files", 0x7d802); };
    CHECK(has(refused("unreadable", { unreadable }), "content 1: Cannot open the files"));

    // One that fails only while it is copied.
    NsdTitle breaking = base();
    breaking.items[0].open = [] {
        Nodes files = exefs(1);
        files.push_back(sample::broken("subsdk0", 5000));
        return std::vector<NsdPart> { { 0, nullptr, files }, { 1, romfs(false), {} } };
    };
    CHECK(has(refused("breaking", { breaking }), "Broken on purpose"));

    NsdTitle larger = base();
    TitleMaker maker("base game v0", Game, 0, NsdMeta_Application);
    maker.add(NsdContent_Program, 0, { { 0, nullptr, exefs(1) } }, true, 9000000); // The console said that there is no data.
    CHECK(has(refused("larger", { maker.finish() }), "were not found"));

    CHECK(has(refused("empty", {}), "Nothing"));

    // Stopped in the middle.
    NsdGame game;
    game.fileName = "stopped.nsd";
    game.titles = { base(), update() };
    Job job;
    int opened = 0;
    game.titles[1].items[0].open = [&job, &opened, open = game.titles[1].items[0].open] {
        job.cancel = ++opened == 2;
        return open();
    };
    CHECK(errorOf([&] { writeNsd(game, card, {}, job); }) == "Cancelled" && opened == 2);
    CHECK(!exists(card + "/stopped.nsd") && !exists(card + "/stopped.nsd.part"));
}

/// The console has only what the update does not replace.
static void holes(const std::string& card)
{
    NsdGame game;
    game.fileName = "holes.nsd";
    game.titles = { base(1, sample::pattern("romfs.bin", 9000000, 6)), update() };
    // The program files of such a game do not open either.
    game.titles[0].items[0].open = [open = game.titles[0].items[0].open] { return std::vector<NsdPart> { open()[0] }; };
    Job job;
    const NsdResult result = writeNsd(game, card, {}, job);
    CHECK(result.notes.size() == 1 && result.notes[0].find("base game v0 is left out") != std::string::npos);
    compare(result.path, game, 1);
    game.titles.pop_back();
    CHECK(errorOf([&] { Job job; writeNsd(game, card, {}, job); }).find("Nothing") == 0);
    game.titles.push_back(addOn());
    CHECK(errorOf([&] { Job job; writeNsd(game, card, {}, job); }).find("cannot be saved on its own") != std::string::npos);
}

static void images()
{
    const NodePtr plain = romfs(false);
    CHECK(!hasModFiles(plain));
    // kaiHEN puts a file that a mod adds after the tables.
    Bytes data = plain->readAll(1 << 30);
    data.resize(alignUp(data.size(), 16) + 5000, 7);
    CHECK(hasModFiles(Node::data("romfs.bin", data)));
    CHECK(!isRomfs(sample::pattern("romfs.bin", 5000, 1)) && !isRomfs(Node::text("romfs.bin", "small")));

    const NodePtr folder = Node::folder("manual", Nodes { Node::folder("a", Nodes { Node::text("b.html", "text"), Node::folder("empty", Nodes()) }), sample::pattern("c.png", 7000, 2) });
    const NodePtr built = Node::data("romfs.bin", buildRomfs(folder));
    CHECK(isRomfs(built) && !hasModFiles(built));
    const NodePtr read = Node::folder("read", openRomfs(built));
    CHECK(find(read, "a/b.html")->readAll() == find(folder, "a/b.html")->readAll() && find(read, "c.png")->readAll() == find(folder, "c.png")->readAll());
    CHECK(find(read, "a/empty") && find(read, "a/empty")->isFolder());
}

/// On FAT32, a file is in pieces.
static void pieces(const std::string& card)
{
    const std::string path = card + "/pieces.bin", text = "0123456789abcdef";
    for (const std::size_t size : { std::size_t(16), std::size_t(7) }) {
        OutputFile out(path + ".part", 7);
        out.write(0, text.data(), size);
        out.finish(size);
        CHECK(putInPlace(out, path) == (size > 7));
    }
    CHECK(contentOf(path) == "0123456" && contentOf(path + ".00") == "0123456" && contentOf(path + ".02") == "ef");
    OutputFile out(path + ".part", 7);
    out.write(0, text.data(), text.size());
    discard(out);
    CHECK(!exists(path + ".part.00") && !exists(path + ".part.02"));
}

int main(int argc, char** argv)
{
    if (argc < 2)
        return 2;
    const std::string card = argv[1];
    removeAll(card);
    makeFolders(card);
    wholeGame(card);
    refusals(card);
    holes(card);
    images();
    pieces(card);
    std::printf("nsd: %s\n", failed ? "FAILED" : "all good");
    return failed != 0;
}
