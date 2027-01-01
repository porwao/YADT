// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which part of a game opens in which way, and how to tell that something is not the original, is known
// from nsd-dump (https://github.com/Ben216k/NSD, Copyright (c) 2026 Ben216k, MIT License: see
// licenses/nsd.txt).
#include "nsd_contents.hpp"

#include "../core/added.hpp"
#include "../core/archive.hpp"
#include "../core/log.hpp"
#include "../core/nacp.hpp"
#include "contents.hpp"
#include "game_files.hpp"
#include "readers.hpp"

#include <algorithm>
#include <sys/stat.h>

namespace yadt::console {

namespace {

/// An update's file that changes nothing has this size, and its data is that of the game.
constexpr u64 NoChanges = 66048;

/// What several files of a game need to know of each other.
struct Game {
    u64 application = 0;
    Owner owner;
    Meta base, update;
    std::vector<Meta> addOns; ///< And their updates.
    int building = 0;         ///< Whether `buildRomfs` makes the same as the console has: 1 yes, -1 no, 0 not tried.
};
using GamePtr = std::shared_ptr<Game>;

bool readable(const NodePtr& node)
{
    try {
        const auto reader = node->open();
        Bytes buffer(0x100000);
        for (u64 at = 0; at < node->size(); at += buffer.size())
            reader->read(at, buffer.data(), std::min<u64>(buffer.size(), node->size() - at));
        return true;
    } catch (const Error&) {
        return false;
    }
}

/// An image that is in memory whole.
Bytes contentOf(const NodePtr& node) { return node->readAll(0x20000000); }

NodePtr image(const Content& content, FsFileSystemType type)
{
    return dataNode("romfs.bin", [content, type] { return openStorage(content, type); });
}

/// Tries `buildRomfs` with a manual or legal text that the console gives out both as an image and as files.
bool buildingWorks(Game& game)
{
    for (const Meta* meta : { &game.base, &game.update })
        for (const auto& content : meta->contents) {
            if (game.building || (content.info.content_type != NcmContentType_HtmlDocument && content.info.content_type != NcmContentType_LegalInformation))
                continue;
            try {
                const Bytes original = contentOf(image(content, FsFileSystemType_ContentManual));
                game.building = buildRomfs(openFiles("files", content, FsFileSystemType_ContentManual)) == original ? 1 : -1;
            } catch (const Error&) { // This one does not open both ways.
            }
        }
    logLine(std::string("Building a RomFS: ") + (game.building > 0 ? "works" : game.building ? "gives something else" : "nothing to try it with"));
    return game.building > 0;
}

/// Manuals, legal texts and icons. Those of an update can have only the changes. Then they open, but
/// cannot be read.
NodePtr smallData(Game& game, const Content& content, bool update, const std::function<bool()>& licences)
{
    const auto type = content.info.content_type == NcmContentType_Control ? FsFileSystemType_ContentControl : FsFileSystemType_ContentManual;
    const bool manual = content.info.content_type == NcmContentType_HtmlDocument;
    NodePtr node;
    try {
        withLicences(licences, [&] { node = image(content, type); });
    } catch (const Error& error) {
        if (!manual || !update || (error.code & 0x3fffff) != NoLicence)
            throw;
    }
    if (!update || (node && readable(node)))
        return node;
    const Content* const before = game.base.find(content.info.content_type, content.info.id_offset);
    if (node && before && content.size() == NoChanges) {
        const NodePtr same = image(*before, type);
        if (same->size() == node->size())
            return same;
    }
    if (!manual)
        throw Error("It has only the changes to the base game");
    const Bytes built = buildRomfs(openJoinedManual(content.program));
    if ((node && node->size() != built.size()) || !buildingWorks(game))
        throw Error("The manual cannot be put together from its files");
    return Node::data("romfs.bin", built);
}

std::vector<NsdPart> program(const Game& game, const Content& content, bool update, const std::function<bool()>& licences)
{
    std::vector<NsdPart> parts;
    // The data first: it shows whether the console has a base game whole. The program files of one that
    // is not whole do not open.
    NodePtr alone, romfs;
    try {
        withLicences(licences, [&] { alone = image(content, ProgramData); });
    } catch (const Error& error) {
        if ((error.code & 0x3fffff) == NoSuchPart)
            alone = nullptr;
        else if (!update)
            throw;
    }
    if (!update)
        romfs = alone;
    else if (joins(content)) {
        const u64 id = content.program;
        try {
            romfs = dataNode("romfs.bin", [id] { return openJoined(id); });
        } catch (const Error& error) {
            if ((error.code & 0x3fffff) != NoSuchPart)
                throw;
        }
        if (romfs && (alone ? alone->size() != romfs->size() : hasModFiles(romfs)))
            throw Error("This game was started with a mod. Turn it off, then close the game and start it again");
    } else if (alone && !game.base.program(content.program) && isRomfs(alone))
        romfs = alone; // A program that only the update has, such as Jamboree TV, is in there whole.
    else
        throw Error("The console puts the data of game and update together only while the game runs. " + joinAdvice(content.program));
    if (romfs)
        parts.push_back({ 1, romfs, {} });
    if (!update && romfs && !isRomfs(romfs))
        return parts; // `writeNsd` sees from this that the console does not have it whole.

    Nodes files;
    Bytes codeInfo;
    withLicences(licences, [&] { files = openExefs(content, game.owner, &codeInfo)->children(); });
    // With this file, kaiHEN gives out the signature of another game.
    struct stat replaced;
    if (!stat(("sdmc:/kaihen/contents/" + titleId(content.program & ~0xfffULL) + "/code_verification.bin").c_str(), &replaced))
        codeInfo.clear();
    const AddedModules added = findAdded(files, "sdmc:");
    if (!added.doubt.empty())
        throw Error(added.doubt);
    files.erase(std::remove_if(files.begin(), files.end(), [&added](const NodePtr& file) { return added.names.count(file->name()); }), files.end());
    const auto patches = patchesFor(files, "sdmc:");
    if (!patches.empty())
        throw Error("There is a mod for its program files. Move it away, then close the game and start it again: " + patches[0]);
    parts.push_back({ 0, nullptr, files, std::move(codeInfo) });

    try {
        parts.push_back({ 2, nullptr, openFiles("logo", content, FsFileSystemType_Logo)->children() });
    } catch (const Error& error) {
        if ((error.code & 0x3fffff) != NoSuchPart)
            throw;
    }
    return parts;
}

/// The console does not count the list of a title's contents among them.
Content listOf(const Meta& meta)
{
    if (const Content* own = meta.find(NcmContentType_Meta, 0))
        return *own;
    Content list;
    list.place = meta.place;
    list.program = meta.key.id;
    if (!meta.contents.empty())
        list.info.attr = meta.contents[0].info.attr;
    list.info.content_type = NcmContentType_Meta;
    NcmContentMetaDatabase database;
    check(ncmOpenContentMetaDatabase(&database, meta.place), "Cannot open the console's list of contents");
    Result result = ncmContentMetaDatabaseGetContentIdByType(&database, &list.info.content_id, &meta.key, NcmContentType_Meta);
    ncmContentMetaDatabaseClose(&database);
    check(result, "Cannot find the list of contents");
    NcmContentStorage storage;
    check(ncmOpenContentStorage(&storage, meta.place), "Cannot open the console's content storage");
    s64 size = 0;
    result = ncmContentStorageGetSizeFromContentId(&storage, &size, &list.info.content_id);
    if (R_SUCCEEDED(result))
        result = ncmContentStorageGetPath(&storage, list.path, sizeof(list.path), &list.info.content_id);
    ncmContentStorageClose(&storage);
    check(result, "Cannot find the list of contents");
    list.info.size_low = static_cast<u32>(size);
    list.info.size_high = static_cast<u8>(size >> 32);
    return list;
}

/// Which add-on an update is for: that is only in its list of contents.
u64 addOnOf(const Meta& update)
{
    for (const auto& file : openFiles("list", listOf(update), FsFileSystemType_ContentMeta)->children()) {
        const Bytes list = file->readAll();
        if (list.size() >= 0x28 && file->name().size() > 5 && !file->name().compare(file->name().size() - 5, 5, ".cnmt"))
            return getLe<u64>(&list[0x20]);
    }
    throw Error("Its list of contents cannot be read");
}

NodePtr addOnData(const Game& game, const Meta& meta, const Content& content, const std::function<bool()>& licences)
{
    NodePtr alone;
    if (meta.key.type != NcmContentMetaType_DataPatch) {
        if (runsAs(game.application))
            prepareAddOn(meta.key.id);
        withLicences(licences, [&] { alone = image(content, FsFileSystemType_ContentData); });
        return alone;
    }
    const u64 addOn = addOnOf(meta);
    const NodePtr joined = dataNode("romfs.bin", [addOn] { return openJoinedAddOn(addOn); });
    try {
        alone = image(content, FsFileSystemType_ContentData);
    } catch (const Error&) { // Then its size cannot be compared.
    }
    if (alone && alone->size() != joined->size())
        throw Error("The console gave out the DLC without its update");
    return joined;
}

const char* kindOf(u8 type)
{
    switch (type) {
        case NcmContentType_Meta: return "list of contents";
        case NcmContentType_Program: return "program";
        case NcmContentType_Data: return "data";
        case NcmContentType_Control: return "icon and name";
        case NcmContentType_HtmlDocument: return "manual";
        case NcmContentType_LegalInformation: return "legal information";
    }
    return "other content";
}

NsdItem itemOf(const GamePtr& game, const Meta& meta, const Content& content, const std::string& label)
{
    NsdItem item;
    item.id = hex(&content.info.content_id, sizeof(content.info.content_id));
    item.size = content.size();
    item.label = label + ", " + kindOf(content.info.content_type);
    item.raw = encryptedFile(content.place, content.info.content_id, item.size, false);
    const auto shared = std::make_shared<Meta>(meta);
    const auto kept = std::make_shared<NodePtr>(); // What took reading to find.
    item.open = [game, shared, content, kept]() -> std::vector<NsdPart> {
        const auto licences = [&] { return loadLicences(*shared, game->application); };
        const bool update = shared->key.type == NcmContentMetaType_Patch;
        switch (content.info.content_type) {
            case NcmContentType_Meta: return { { 0, nullptr, openFiles("list", content, FsFileSystemType_ContentMeta)->children() } };
            case NcmContentType_Program: return program(*game, content, update, licences);
            case NcmContentType_Data: return { { 0, addOnData(*game, *shared, content, licences), {} } };
            case NcmContentType_Control: case NcmContentType_HtmlDocument: case NcmContentType_LegalInformation:
                if (!*kept)
                    *kept = smallData(*game, content, update, licences);
                return { { 0, *kept, {} } };
        }
        throw Error("Contents of type " + std::to_string(content.info.content_type) + " are not known");
    };
    return item;
}

NsdTitle titleOf(const GamePtr& game, const Meta& meta, const std::string& label)
{
    NsdTitle title;
    title.label = label + " v" + std::to_string(meta.key.version);
    title.meta = itemOf(game, meta, listOf(meta), title.label);
    for (const auto& content : meta.contents)
        if (content.info.content_type != NcmContentType_Meta && content.info.content_type != NcmContentType_DeltaFragment)
            title.items.push_back(itemOf(game, meta, content, title.label));
    return title;
}

/// The updates of a game's add-ons, the newest of each.
std::vector<Meta> addOnUpdates(u64 application)
{
    std::set<u64> ids;
    for (const auto place : GamePlaces) {
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, place)))
            continue;
        std::vector<NcmApplicationContentMetaKey> keys(4096);
        s32 total = 0, count = 0;
        if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&database, &total, &count, keys.data(), keys.size(), NcmContentMetaType_DataPatch)))
            for (s32 i = 0; i < count; i++)
                if (keys[i].application_id == application)
                    ids.insert(keys[i].key.id);
        ncmContentMetaDatabaseClose(&database);
    }
    std::vector<Meta> updates;
    for (const u64 id : ids)
        updates.push_back(findMeta(id));
    return updates;
}

/// The version as players know it, of the program that gives the file its name.
std::string displayVersion(const Game& game, u64 program)
{
    const Content* best = nullptr;
    int most = -1;
    for (const Meta* meta : { &game.base, &game.update })
        for (const auto& content : meta->contents) {
            const int score = (content.program == program ? 2 : 0) + (meta == &game.update);
            if (content.info.content_type == NcmContentType_Control && score > most) {
                most = score;
                best = &content;
            }
        }
    try {
        for (const auto& file : best ? openFiles("control", *best, FsFileSystemType_ContentControl)->children() : Nodes())
            if (file->name() == "control.nacp")
                return parseNacp(file->readAll()).displayVersion;
    } catch (const Error& error) {
        logLine(std::string("NACP: ") + error.what());
    }
    return "";
}

} // namespace

NsdGame nsdOf(const Title& title, const Choice& choice, Job& job)
{
    job.say("Opening " + title.name);
    const auto mods = modsOf(title.id);
    if (!mods.empty())
        throw Error("An NSD must not have mods in it. Move them away, then close the game and start it again:\n" + mods[0]);
    const bool running = runsAs(title.id);
    const auto game = std::make_shared<Game>();
    game->application = title.id;
    game->base = findMeta(title.id);
    if (!game->base)
        throw Error("This game's data is not on the console. Is its cartridge inserted?");
    game->owner = { title.id, game->base.place };
    if (choice.update && title.updateVersion) {
        if (!running)
            throw Error("An NSD is always complete, and the console puts the data of game and update together only while the game runs. Start kaiHEN through this very game, and YADT from there.\n\n"
                        "Or turn \"With update\" off for an NSD of the base game");
        game->update = findMeta(title.id | 0x800);
    }
    for (const auto& addOn : choice.addOns ? title.addOns : std::vector<InstalledAddOn>())
        game->addOns.push_back(findMeta(addOn.id));
    for (auto& update : choice.addOns && choice.update ? addOnUpdates(title.id) : std::vector<Meta>()) {
        if (running)
            game->addOns.push_back(std::move(update));
        else
            job.problem("An update of a DLC is left out. The console gives it out only while the game runs");
    }

    NsdGame nsd;
    nsd.titles.push_back(titleOf(game, game->base, "base game"));
    if (game->update)
        nsd.titles.push_back(titleOf(game, game->update, "update"));
    for (const auto& addOn : game->addOns)
        nsd.titles.push_back(titleOf(game, addOn, (addOn.key.type == NcmContentMetaType_DataPatch ? "update of DLC " : "DLC ") + std::to_string(addOn.key.id & 0xfff)));

    // The file goes by its program for Switch 2, so that such an edition is not taken for the older game.
    u64 name = 0;
    for (const Meta* meta : { &game->base, &game->update })
        for (const auto& content : meta->contents)
            if (content.info.content_type == NcmContentType_Program && content.program >> 56 == 4 && (!name || content.program < name))
                name = content.program;
    if (!name)
        name = title.id;
    const std::string version = displayVersion(*game, name);
    nsd.fileName = nsdName(title.name, name, version.empty() ? title.displayVersion : version);
    return nsd;
}

int cores()
{
    u64 mask = 0;
    return R_SUCCEEDED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) && mask ? __builtin_popcountll(mask) : 3;
}

} // namespace yadt::console
