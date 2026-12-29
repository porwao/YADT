// SPDX-License-Identifier: GPL-3.0-or-later
#include "games.hpp"

#include "../core/added.hpp"
#include "../core/archive.hpp"
#include "../core/log.hpp"
#include "../core/nacp.hpp"
#include "contents.hpp"
#include "game_files.hpp"
#include "readers.hpp"

#include <algorithm>
#include <map>
#include <sys/stat.h>

namespace yadt::console {

namespace {

void readRomfs(Program& program, const Content* base, const Content* update)
{
    if (update && joins(*update)) {
        const u64 id = program.id;
        program.romfs = dataNode("romfs.bin", [id] { return openJoined(id); });
        return;
    }
    // When only the update has this program, its data can be complete, or only the changes to another one.
    const Content copy = update ? *update : *base;
    const NodePtr romfs = dataNode("romfs.bin", [copy] { return openStorage(copy, ProgramData); });
    bool whole = false;
    try {
        whole = isRomfs(romfs) && !openRomfs(romfs).empty();
    } catch (const Error& error) {
        logLine(titleId(program.id) + ": " + error.what());
    }
    if (!whole)
        throw Error(update ? "The console puts the data of game and update together only while the game runs. " + joinAdvice(program.id)
                           : "The console keeps only those files of the base game that its update does not replace");
    program.romfs = romfs;
}

using Licences = std::function<bool()>;

void attempt(std::vector<std::string>& problems, const std::string& part, const Licences& licences, const std::function<void()>& run)
{
    try {
        withLicences(licences, run);
    } catch (const Cancelled&) {
        throw;
    } catch (const Error& error) {
        problems.push_back(part + ": " + error.what());
        logLine(problems.back());
    }
}

/// Leaves out what kaiHEN adds to the program files of every game.
NodePtr withoutAdded(const NodePtr& exefs, std::vector<std::string>& notes)
{
    const AddedModules added = findAdded(exefs->children(), "sdmc:");
    if (!added.doubt.empty())
        notes.push_back("Note on exefs: " + added.doubt);
    if (added.names.empty())
        return exefs;
    std::string list;
    for (const auto& name : added.names)
        list += (list.empty() ? "" : ", ") + name;
    notes.push_back("Left out of exefs, because kaiHEN or a plugin of it adds them and they are not the game's: " + list);
    return Node::folder("exefs", [exefs, names = added.names] {
        Nodes files = exefs->children();
        files.erase(std::remove_if(files.begin(), files.end(), [&names](const NodePtr& file) { return names.count(file->name()); }), files.end());
        return files;
    }, false);
}

/// Opens the parts of a program: those of the update where it has them, else those of the base game.
/// Either can be empty.
void readParts(Program& program, const Meta& base, const Meta& update, const Owner& owner, const Licences& licences)
{
    const Content* const first = base.program(program.id);
    const Content* const second = update.program(program.id);
    const Content& newest = second ? *second : *first;
    program.version = second ? update.key.version : base.key.version;
    program.source = !second ? "base game v" + std::to_string(base.key.version)
        : first ? "base game with update v" + std::to_string(update.key.version) : "update v" + std::to_string(update.key.version);
    // The data first: it shows whether the console has this version whole.
    if (program.partial)
        program.problems.push_back("romfs: the console puts the data of game and update together only while the game runs, so of the update there are only the program files (exefs). "
            + joinAdvice(program.id));
    else
        attempt(program.problems, "romfs", licences, [&] { readRomfs(program, first, second); });
    attempt(program.problems, "exefs", licences, [&] { program.exefs = withoutAdded(openExefs(newest, owner), program.notes); });

    const u8 offset = newest.info.id_offset;
    const auto part = [&](u8 type) {
        const Content* content = update.find(type, offset);
        if (!content)
            content = base.find(type, offset);
        return content ? content : (base ? base : update).find(type, 0);
    };
    if (const Content* control = part(NcmContentType_Control))
        attempt(program.problems, "icon and name", licences, [&] { program.control = openFiles("control", *control, FsFileSystemType_ContentControl)->children(); });
    // The logo at the start of the game is in a part of its own, which not every game has.
    try {
        program.extras.push_back(openFiles("logo", newest, FsFileSystemType_Logo));
    } catch (const Error& error) {
        logLine("No logo in " + titleId(program.id) + ": " + error.what());
    }
    if (program.partial)
        return; // The rest is in the base game's folder, and an update may hold only the changes to it.
    if (const Content* manual = part(NcmContentType_HtmlDocument))
        attempt(program.problems, "manual", licences, [&] { program.extras.push_back(openFiles("manual", *manual, FsFileSystemType_ContentManual)); });
    if (const Content* legal = part(NcmContentType_LegalInformation))
        attempt(program.problems, "legal information", licences, [&] { program.extras.push_back(openFiles("legal", *legal, FsFileSystemType_ContentManual)); });
}

/// The version as players know it, from the NACP that goes with a program.
std::string versionIn(const Nodes& control)
{
    try {
        for (const auto& file : control)
            if (file->name() == "control.nacp")
                return parseNacp(file->readAll()).displayVersion;
    } catch (const Error& error) {
        logLine(std::string("NACP: ") + error.what());
    }
    return "";
}

/// Program folders and labels. Titles for both consoles have the version for each.
void label(std::vector<Program>& programs)
{
    if (programs.size() < 2)
        return;
    std::map<u8, int> kinds;
    for (const auto& program : programs)
        kinds[program.id >> 56]++;
    for (auto& program : programs) {
        const u8 kind = program.id >> 56;
        if (programs.size() == 2 && kinds.size() == 2) {
            program.label = kind == 4 ? "Switch 2 version" : "Switch 1 version";
            program.folder = kind == 4 ? "game_switch2" : "game_switch1";
        } else {
            const u32 number = program.id & 0xff;
            program.label = "Program " + std::to_string(number);
            program.folder = number ? "game_program" + std::to_string(number) : "game";
        }
    }
}

std::vector<Program> findPrograms(const Meta& base, const Meta& update)
{
    std::vector<Program> programs;
    for (const auto* meta : { &base, &update })
        for (const auto& content : meta->contents) {
            if (content.info.content_type != NcmContentType_Program)
                continue;
            const u64 id = content.program;
            if (std::any_of(programs.begin(), programs.end(), [id](const Program& program) { return program.id == id; }))
                continue;
            Program program;
            program.id = id;
            programs.push_back(program);
        }
    label(programs);
    return programs;
}

void readControl(Title& title)
{
    static std::vector<u8> buffer(sizeof(NacpStruct) + 0x100000); // Icons for Switch 2 can be large.
    auto* data = reinterpret_cast<NsApplicationControlData*>(buffer.data());
    u64 size = 0;
    u32 unknown = 0;
    Result result = 0;
    // The command of firmware 19 first, as the older one refuses most Switch 2 titles. Only what the
    // system has stored: from another source, it would load the game's icon for the HOME Menu anew.
    for (int i = 0; i < 5 && size < sizeof(NacpStruct); i++) { // The game, then its Switch 2 Edition, with the larger icon first.
        size = 0;
        result = i < 4 ? nsGetApplicationControlData2(NsApplicationControlSource_CacheOnly, title.id, data, buffer.size(), i % 2, i / 2, &size, &unknown)
                       : nsGetApplicationControlData(NsApplicationControlSource_CacheOnly, title.id, data, buffer.size(), &size);
        if (R_FAILED(result))
            size = 0;
    }
    if (size < sizeof(NacpStruct)) {
        logLine("No name for " + titleId(title.id) + ": " + resultText(result));
        return;
    }
    const Nacp nacp = parseNacp(Bytes(buffer.begin(), buffer.begin() + sizeof(NacpStruct)));
    if (const auto* name = nacp.best("en-us")) {
        title.name = name->name;
        title.publisher = name->publisher;
    }
    title.displayVersion = nacp.displayVersion;
    title.icon.assign(buffer.begin() + sizeof(NacpStruct), buffer.begin() + std::min<u64>(size, buffer.size()));
}

} // namespace

std::vector<Title> listTitles(const Job& job)
{
    std::map<u64, Title> titles;
    for (const auto place : GamePlaces) {
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, place)))
            continue;
        std::vector<NcmApplicationContentMetaKey> keys(4096);
        for (const auto type : { NcmContentMetaType_Application, NcmContentMetaType_Patch, NcmContentMetaType_AddOnContent }) {
            s32 total = 0, count = 0;
            const Result result = ncmContentMetaDatabaseListApplication(&database, &total, &count, keys.data(), keys.size(), type);
            if (R_FAILED(result)) {
                logLine("Cannot list the games in storage " + std::to_string(place) + ": " + resultText(result));
                continue;
            }
            for (s32 i = 0; i < count; i++) {
                const auto& key = keys[i].key;
                Title& title = titles[keys[i].application_id];
                title.id = keys[i].application_id;
                if (type == NcmContentMetaType_Application) {
                    title.version = std::max(title.version, key.version);
                    title.cartridge |= place == NcmStorageId_GameCard;
                } else if (type == NcmContentMetaType_Patch)
                    title.updateVersion = std::max(title.updateVersion, key.version);
                else {
                    const auto known = std::find_if(title.addOns.begin(), title.addOns.end(), [&key](const InstalledAddOn& a) { return a.id == key.id; });
                    if (known == title.addOns.end())
                        title.addOns.push_back({ key.id, key.version });
                    else
                        known->version = std::max(known->version, key.version);
                }
            }
        }
        ncmContentMetaDatabaseClose(&database);
    }
    std::vector<Title> list;
    for (auto& entry : titles) {
        job.check();
        readControl(entry.second);
        if (entry.second.name.empty())
            entry.second.name = titleId(entry.first);
        list.push_back(std::move(entry.second));
    }
    std::sort(list.begin(), list.end(), [](const Title& a, const Title& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
    return list;
}

std::map<u64, u64> storedSizes(const Job& job)
{
    std::map<u64, u64> sizes;
    for (const auto place : GamePlaces) {
        try {
            std::map<u64, u32> versions; // Only the newest one counts.
            for (const auto& title : storedTitles(place, job))
                if (!versions.count(title.key.id) || title.key.version > versions[title.key.id]) {
                    versions[title.key.id] = title.key.version;
                    sizes[title.key.id] = title.size;
                }
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) { // Such as without a cartridge.
            logLine("Sizes in storage " + std::to_string(place) + ": " + error.what());
        }
    }
    return sizes;
}

bool canJoin(const Title& title) { return runsAs(title.id); }

std::vector<std::pair<u64, std::string>> programsOf(const Title& title)
{
    std::vector<std::pair<u64, std::string>> list;
    for (const auto& program : findPrograms(findMeta(title.id), findMeta(title.id | 0x800)))
        list.emplace_back(program.id, program.label.empty() ? "Game" : program.label);
    return list;
}

GameContent readGame(const Title& title, const Choice& choice, Job& job)
{
    GameContent game;
    game.id = title.id;
    game.name = title.name;
    game.displayVersion = title.displayVersion;
    job.say("Opening " + title.name);
    const Meta base = findMeta(title.id);
    const Meta update = choice.update && title.updateVersion ? findMeta(title.id | 0x800) : Meta();
    if (!base && !update)
        throw Error("This game's data is not on the console. Is its cartridge inserted?");
    if (!base)
        game.notes.push_back("The game itself is not on this console, only its update.");
    if (!choice.update && title.updateVersion)
        game.notes.push_back("Update v" + std::to_string(title.updateVersion) + " is installed, but the base game was chosen.");

    const auto licences = [&] {
        const bool first = loadLicences(base, title.id), second = loadLicences(update, title.id);
        return first || second;
    };
    const Owner owner = { title.id, base ? base.place : update.place };
    for (auto& program : findPrograms(base, update)) {
        job.check();
        if (!choice.programs.empty() && !choice.programs.count(program.id))
            continue;
        const auto add = [&](Program& whole) {
            game.version = std::max(game.version, whole.version);
            if (const std::string version = versionIn(whole.control); !version.empty())
                game.displayVersion = version;
            game.programs.push_back(std::move(whole));
        };
        const Content* const second = update.program(program.id);
        if (!base.program(program.id) || !second || joins(*second)) {
            readParts(program, base, update, owner, licences);
            add(program);
            continue;
        }
        // The console gives out the joined data only to the running game. So this is the base game as
        // a whole, and next to it what can be read of the update: never a mixture of both.
        Program newer = program;
        newer.partial = true;
        newer.folder += "_update";
        newer.label += (newer.label.empty() ? "Update v" : ", update v") + std::to_string(update.key.version);
        if (program.label.empty())
            program.label = "Base game";
        readParts(program, base, Meta(), owner, licences);
        add(program);
        readParts(newer, Meta(), update, owner, licences);
        game.partsOf = update.key.version;
        game.programs.push_back(std::move(newer));
    }

    if (game.partsOf == game.version)
        game.partsOf = 0; // Such as with a Switch 2 Edition, whose other version is whole.

    for (const auto& installed : choice.addOns ? title.addOns : std::vector<InstalledAddOn>()) {
        job.check();
        AddOn addOn;
        addOn.id = installed.id;
        addOn.version = installed.version;
        addOn.name = title.name + " DLC " + std::to_string(installed.id & 0xfff);
        const Meta meta = findMeta(installed.id);
        addOn.source = "add-on v" + std::to_string(meta.key.version);
        attempt(addOn.problems, "data", [&] { return loadLicences(meta, title.id); }, [&] {
            const Content* const data = meta.find(NcmContentType_Data, 0);
            if (!data)
                throw Error("It has no data of its own; it only unlocks something in the game");
            const Content copy = *data;
            const u64 id = installed.id;
            try {
                addOn.romfs = dataNode("romfs.bin", [copy] { return openStorage(copy, FsFileSystemType_ContentData); });
            } catch (const Error& error) {
                logLine("DLC " + titleId(id) + " by its path: " + error.what());
                addOn.romfs = dataNode("romfs.bin", [id, copy] { return openDataTitle(id, copy.place, "Cannot open the DLC"); });
            }
        });
        game.addOns.push_back(std::move(addOn));
    }
    return game;
}

std::vector<std::string> modsOf(u64 id)
{
    std::vector<std::string> mods;
    const u64 low = id & 0x00ffffffffffffff;
    for (const u64 program : std::initializer_list<u64> { id, low | u64(4) << 56, low | u64(1) << 56 }) {
        const std::string folder = "sdmc:/kaihen/contents/" + titleId(program & ~0xfffULL);
        for (const char* part : { "/exefs", "/exefs.nsp", "/romfs", "/romfs.bin" }) {
            struct stat info;
            const std::string path = folder + part;
            if (!stat(path.c_str(), &info) && std::find(mods.begin(), mods.end(), path) == mods.end())
                mods.push_back(path);
        }
    }
    return mods;
}

} // namespace yadt::console
