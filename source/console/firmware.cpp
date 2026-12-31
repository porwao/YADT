// SPDX-License-Identifier: GPL-3.0-or-later
//
// That a system program's data opens by its path on a Switch 2, and with which commands, is known from
// kaiHEN and from ns2-fwftp by onijuiku (https://github.com/onijuiku-rgb/NS2-FWFTP).
#include "firmware.hpp"

#include "../core/archive.hpp"
#include "../core/log.hpp"
#include "../core/sounds.hpp"
#include "contents.hpp"
#include "game_files.hpp"
#include "readers.hpp"

#include <algorithm>
#include <map>

namespace yadt::console {

std::string firmwareVersion()
{
    if (R_FAILED(setsysInitialize()))
        return "";
    SetSysFirmwareVersion version = {};
    const Result result = setsysGetFirmwareVersion(&version);
    setsysExit();
    return R_SUCCEEDED(result) ? version.display_version : "";
}

NodePtr firmwareFolder(const Job& job)
{
    const std::string version = firmwareVersion();
    return Node::folder("Firmware" + (version.empty() ? "" : " " + version), encryptedFiles(NcmStorageId_BuiltInSystem, job));
}

namespace {

struct SystemTitle {
    u64 id;
    u8 attributes; ///< Of its program: for which console it is made.
};

std::vector<SystemTitle> systemTitles(NcmContentMetaType type)
{
    NcmContentMetaDatabase database;
    check(ncmOpenContentMetaDatabase(&database, NcmStorageId_BuiltInSystem), "Cannot open the console's list of contents");
    std::vector<NcmContentMetaKey> keys(1024);
    s32 total = 0, count = 0;
    const Result result = ncmContentMetaDatabaseList(&database, &total, &count, keys.data(), keys.size(), type, 0, 0, ~0ULL, NcmContentInstallType_Full);
    std::vector<SystemTitle> titles;
    for (s32 i = 0; R_SUCCEEDED(result) && i < count; i++) {
        SystemTitle title = { keys[i].id, 0 };
        NcmContentInfo infos[16];
        s32 contents = 0;
        if (type == NcmContentMetaType_SystemProgram && R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&database, &contents, infos, 16, &keys[i], 0)))
            for (s32 k = 0; k < contents; k++)
                if (infos[k].content_type == NcmContentType_Program)
                    title.attributes = infos[k].attr & FsContentAttributes_All;
        titles.push_back(title);
    }
    ncmContentMetaDatabaseClose(&database);
    check(result, "Cannot list the firmware");
    std::sort(titles.begin(), titles.end(), [](const SystemTitle& a, const SystemTitle& b) { return a.id < b.id; });
    return titles;
}

/// The apps that people know, by a list from Malev0. The system itself has no names for them.
std::string nameOf(u64 id)
{
    static const std::map<u64, const char*> names = {
        { 0x0400000000001000, "HOME Menu" },
        { 0x0400000000001001, "PIN entry" },
        { 0x0400000000001003, "Controllers" },
        { 0x0400000000001005, "Viewer" },
        { 0x0400000000001007, "User selection" },
        { 0x0400000000001008, "Keyboard" },
        { 0x0400000000001009, "Mii editor" },
        { 0x040000000000100c, "Quick menu and notifications" },
        { 0x040000000000100d, "Album" },
        { 0x040000000000100e, "System settings" },
        { 0x040000000000100f, "Offline web pages" },
        { 0x0400000000001013, "User page" },
        { 0x0400000000001015, "Maintenance mode" },
        { 0x0400000000001041, "Keyboard for Switch 1 games" },
        { 0x0400000000001042, "System web pages" },
        { 0x0400000000001043, "Web pages" },
        { 0x0400000000001045, "News" },
        { 0x0400000000001048, "GameShare" },
        { 0x040000000000104b, "Offline web pages, second" },
        { 0x040000000000104d, "HDR setup" },
        { 0x0400000000001054, "Virtual game cards" },
    };
    const auto name = names.find(id);
    return name == names.end() ? titleId(id) : std::string(name->second) + " [" + titleId(id) + "]";
}

OpenedData openProgramData(u64 id)
{
    const Meta meta = findSystemMeta(id);
    const Content* program = meta.find(NcmContentType_Program, 0);
    if (!program)
        throw Error("The console does not tell where the data (romfs) is");
    try {
        return openStorage(*program, ProgramData);
    } catch (const Error& error) {
        if (error.code == NoSuchPart)
            throw;
        logLine(titleId(id) + ": " + error.what() + ", trying the other command");
        const struct {
            u8 attributes;
            u8 padding[3];
            u32 type;
        } in = { program->attributes(), {}, static_cast<u32>(ProgramData) };
        try { // OpenDataStorageByPathForBatchRead, since 23.0.0. What it opens reads like any other storage.
            return openWith<OpenedData>(213, in, "Cannot open the files", program->path);
        } catch (const Error& second) {
            logLine(second.what());
        }
        throw;
    }
}

} // namespace

NodePtr systemDataFolder()
{
    Nodes folders;
    for (const auto& title : systemTitles(NcmContentMetaType_SystemData))
        folders.push_back(Node::folder(titleId(title.id), [id = title.id] {
            return openRomfs(dataNode("romfs.bin", [id] { return openDataTitle(id, NcmStorageId_BuiltInSystem, "Cannot open the system data"); }));
        }, false));
    return sparing(Node::folder("System data", std::move(folders)));
}

NodePtr systemProgramsFolder()
{
    Nodes folders;
    for (const auto& title : systemTitles(NcmContentMetaType_SystemProgram))
        folders.push_back(Node::folder(nameOf(title.id), [title] {
            Nodes parts = { fileSystemNode("exefs", [title] { return openProgram(title.id, NcmStorageId_BuiltInSystem, title.attributes, "Cannot open the program"); }) };
            try {
                parts.push_back(Node::folder("romfs", openRomfs(dataNode("romfs.bin", [id = title.id] { return openProgramData(id); }))));
            } catch (const Error& error) {
                if (error.code != NoSuchPart) // Most programs have none. Any other problem shows when somebody looks into it.
                    parts.push_back(Node::folder("romfs", [error]() -> Nodes { throw error; }, false));
            }
            return parts;
        }, false));
    return sparing(Node::folder("System programs", std::move(folders)));
}

NodePtr systemSounds(Job& job)
{
    std::string overview = "Firmware " + firmwareVersion() + ", YADT " APP_VERSION "\n";
    Nodes folders;
    std::size_t all = 0;
    for (const auto& kind : { systemProgramsFolder(), systemDataFolder() })
        for (const auto& title : kind->children()) {
            job.check();
            job.say("Looking for sounds: " + title->name() + (all ? ", " + std::to_string(all) + " so far" : ""));
            const auto problem = [&job, &title](const std::string& text) { job.problem(title->name() + ": " + text); };
            FoundSounds found;
            try {
                const NodePtr romfs = kind->name() == "System data" ? title : childOf(title, "romfs");
                if (romfs)
                    found = findSounds(romfs, job, problem);
            } catch (const Cancelled&) {
                throw;
            } catch (const Error& error) {
                problem(error.what());
                continue;
            }
            if (found.originals.empty())
                continue;
            all += found.count;
            overview += "\n" + title->name() + ": " + std::to_string(found.count) + (found.count == 1 ? " sound\n" : " sounds\n");
            for (const auto& note : found.notes)
                overview += "    " + note + "\n";
            if (found.unread)
                problem(std::to_string(found.unread) + " sounds are in a format that YADT cannot turn into WAV yet, so they are saved as they are");
            found.sounds.push_back(Node::folder("Original files", std::move(found.originals)));
            folders.push_back(Node::folder(title->name(), std::move(found.sounds)));
        }
    if (folders.empty())
        throw Error("No sounds were found" + (job.problems().empty() ? "" : ". " + job.problems().back()));
    overview += "\n" + std::to_string(all) + " sounds in all\n";
    logLine(overview);
    folders.push_back(Node::text("Overview.txt", overview));
    return Node::folder("System sounds", std::move(folders));
}

} // namespace yadt::console
