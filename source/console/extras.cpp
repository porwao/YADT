// SPDX-License-Identifier: GPL-3.0-or-later
#include "extras.hpp"

#include "../core/archive.hpp"
#include "../core/log.hpp"
#include "firmware.hpp"
#include "readers.hpp"

#include <algorithm>
#include <map>

namespace yadt::console {

namespace {

/// Starts a service of the system for as long as the object lives.
class ServiceUse {
public:
    ServiceUse(Result result, void (*exit)(), const std::string& what) : exit_(exit) { check(result, "The console's " + what + " service is not available"); }
    ~ServiceUse() { exit_(); }
    ServiceUse(const ServiceUse&) = delete;
    ServiceUse& operator=(const ServiceUse&) = delete;
private:
    void (*exit_)();
};

std::string csv(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
        out += c == '"' ? "\"\"" : std::string(1, c);
    return out + "\"";
}

/// The names of the users, by ID, as far as the console tells them.
std::map<std::string, std::string> users()
{
    std::map<std::string, std::string> names;
    if (R_FAILED(accountInitialize(AccountServiceType_System)))
        return names;
    AccountUid uids[ACC_USER_LIST_SIZE];
    s32 count = 0;
    if (R_SUCCEEDED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &count)))
        for (s32 i = 0; i < count; i++) {
            AccountProfile profile;
            AccountProfileBase base = {};
            if (R_FAILED(accountGetProfile(&profile, uids[i])))
                continue;
            if (R_SUCCEEDED(accountProfileGet(&profile, nullptr, &base)))
                names[hex(&uids[i], sizeof(uids[i]))] = std::string(base.nickname, strnlen(base.nickname, sizeof(base.nickname)));
            accountProfileClose(&profile);
        }
    accountExit();
    return names;
}

std::vector<FsSaveDataInfo> listSaves(FsSaveDataSpaceId space)
{
    FsSaveDataInfoReader reader;
    check(fsOpenSaveDataInfoReader(&reader, space), "Cannot list the save data");
    std::vector<FsSaveDataInfo> saves;
    Result result;
    while (true) {
        FsSaveDataInfo infos[32];
        s64 count = 0;
        result = fsSaveDataInfoReaderRead(&reader, infos, 32, &count);
        if (R_FAILED(result) || count <= 0)
            break;
        saves.insert(saves.end(), infos, infos + count);
    }
    fsSaveDataInfoReaderClose(&reader);
    check(result, "Cannot list the save data");
    return saves;
}

NodePtr saveNode(const std::string& name, const FsSaveDataInfo& info)
{
    FsSaveDataAttribute attribute = {};
    attribute.application_id = info.application_id;
    attribute.uid = info.uid;
    attribute.system_save_data_id = info.system_save_data_id;
    attribute.save_data_type = info.save_data_type;
    attribute.save_data_rank = info.save_data_rank;
    attribute.save_data_index = info.save_data_index;
    const auto space = static_cast<FsSaveDataSpaceId>(info.save_data_space_id);
    return fileSystemNode(name, [attribute, space] {
        FsFileSystem fs;
        // The only save data call that cannot write. The system's own saves have no such call.
        check(attribute.save_data_type == FsSaveDataType_System ? fsOpenSaveDataFileSystemBySystemSaveDataId(&fs, space, &attribute)
                                                                : fsOpenReadOnlySaveDataFileSystem(&fs, space, &attribute), "Cannot open the save data");
        return fs;
    });
}

std::string saveName(const FsSaveDataInfo& info, const std::map<std::string, std::string>& names)
{
    const char* const types[] = { "System", "User", "BCAT", "Device", "Temporary", "Cache", "SystemBcat" };
    std::string name = info.save_data_type < 7 ? types[info.save_data_type] : "Type " + std::to_string(info.save_data_type);
    const auto user = names.find(hex(&info.uid, sizeof(info.uid)));
    if (user != names.end())
        name += " " + safeName(user->second, true);
    if (info.save_data_index)
        name += " " + std::to_string(info.save_data_index);
    return name;
}

NodePtr gameSaves(Job& job)
{
    std::map<u64, std::string> titles;
    for (const auto& title : listTitles(job))
        titles[title.id] = title.name;
    const auto names = users();
    std::map<u64, Nodes> games;
    for (const auto space : { FsSaveDataSpaceId_User, FsSaveDataSpaceId_SdUser }) {
        try {
            for (const auto& info : listSaves(space))
                games[info.application_id].push_back(saveNode(saveName(info, names), info));
        } catch (const Error& error) {
            job.problem(error.what());
        }
    }
    Nodes folders;
    for (auto& game : games) {
        const auto title = titles.find(game.first);
        folders.push_back(Node::folder((title == titles.end() ? "" : safeName(title->second, true) + " ") + "[" + titleId(game.first) + "]", std::move(game.second)));
    }
    return Node::folder("Saves", std::move(folders));
}

NodePtr systemSaves(Job&)
{
    Nodes folders;
    for (const auto& info : listSaves(FsSaveDataSpaceId_System))
        folders.push_back(saveNode(titleId(info.system_save_data_id), info));
    return Node::folder("System saves", std::move(folders));
}

NodePtr album(Job& job)
{
    Nodes folders;
    for (const auto place : { FsImageDirectoryId_Nand, FsImageDirectoryId_Sd }) {
        const auto open = [place] {
            FsFileSystem fs;
            check(fsOpenImageDirectoryFileSystem(&fs, place), "Cannot open the album");
            return fs;
        };
        try {
            FsFileSystem fs = open();
            fsFsClose(&fs);
            folders.push_back(fileSystemNode(place == FsImageDirectoryId_Nand ? "Console" : "SD card", open));
        } catch (const Error& error) {
            job.problem(error.what());
        }
    }
    if (folders.empty())
        throw Error(job.problems().back());
    return Node::folder("Album", std::move(folders));
}

NodePtr titleList(Job& job)
{
    std::string text = "Title ID,Name,Publisher,Version,Base version,Update version,Add-ons,Cartridge\n";
    for (const auto& title : listTitles(job))
        text += titleId(title.id) + "," + csv(title.name) + "," + csv(title.publisher) + "," + csv(title.displayVersion) + "," + std::to_string(title.version) + ","
            + std::to_string(title.updateVersion) + "," + std::to_string(title.addOns.size()) + "," + (title.cartridge ? "yes" : "no") + "\n";
    return Node::text("Title list.csv", text);
}

NodePtr icons(Job& job)
{
    Nodes files;
    for (const auto& title : listTitles(job))
        if (!title.icon.empty())
            files.push_back(Node::data(dumpName(title.name, title.id, std::max(title.version, title.updateVersion)) + ".jpg", title.icon));
    return Node::folder("Icons", std::move(files));
}

NodePtr playTime(Job& job)
{
    const ServiceUse use(pdmqryInitialize(), pdmqryExit, "play time");
    std::string text = "Title ID,Name,Hours,Times started\n";
    for (const auto& title : listTitles(job)) {
        PdmPlayStatistics stats = {};
        if (R_FAILED(pdmqryQueryPlayStatisticsByApplicationId(title.id, false, &stats)))
            continue;
        char hours[32];
        std::snprintf(hours, sizeof(hours), "%.1f", stats.playtime / 3.6e12);
        text += titleId(title.id) + "," + csv(title.name) + "," + hours + "," + std::to_string(stats.total_launches) + "\n";
    }
    return Node::text("Play time.csv", text);
}

NodePtr pictures(Job& job)
{
    const ServiceUse use(accountInitialize(AccountServiceType_System), accountExit, "user");
    AccountUid uids[ACC_USER_LIST_SIZE];
    s32 count = 0;
    check(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &count), "Cannot list the users");
    Nodes files;
    for (s32 i = 0; i < count; i++) {
        AccountProfile profile;
        if (R_FAILED(accountGetProfile(&profile, uids[i])))
            continue;
        AccountProfileBase base = {};
        u32 size = 0, read = 0;
        accountProfileGet(&profile, nullptr, &base);
        Result result = accountProfileGetImageSize(&profile, &size);
        Bytes image(size);
        if (R_SUCCEEDED(result))
            result = accountProfileLoadImage(&profile, image.data(), image.size(), &read);
        accountProfileClose(&profile);
        const std::string name = safeName(std::string(base.nickname, strnlen(base.nickname, sizeof(base.nickname))), true);
        if (R_FAILED(result))
            job.problem("Picture of " + name + ": " + resultText(result));
        else
            files.push_back(Node::data(std::to_string(i + 1) + " " + name + ".jpg", std::move(image)));
    }
    return Node::folder("User pictures", std::move(files));
}

NodePtr fonts(Job&)
{
    const ServiceUse use(plInitialize(PlServiceType_User), plExit, "font");
    const char* const names[] = { "Standard", "Chinese simplified", "Chinese simplified extra", "Chinese traditional", "Korean", "Symbols" };
    Nodes files;
    for (int i = 0; i < PlSharedFontType_Total; i++) {
        PlFontData font = {};
        if (R_FAILED(plGetSharedFontByType(&font, static_cast<PlSharedFontType>(i))))
            continue;
        const u8* const data = static_cast<const u8*>(font.address);
        files.push_back(Node::data((i < 6 ? names[i] : "Font " + std::to_string(i)) + std::string(".ttf"), Bytes(data, data + font.size)));
    }
    return Node::folder("Fonts", std::move(files));
}

NodePtr cartridge(Job& job)
{
    FsDeviceOperator device;
    check(fsOpenDeviceOperator(&device), "Cannot reach the cartridge slot");
    bool inserted = false;
    FsGameCardHandle handle = {};
    Result result = fsDeviceOperatorIsGameCardInserted(&device, &inserted);
    if (R_SUCCEEDED(result) && inserted)
        result = fsDeviceOperatorGetGameCardHandle(&device, &handle);
    fsDeviceOperatorClose(&device);
    check(result, "Cannot read the cartridge");
    if (!inserted)
        throw Error("No cartridge is inserted");

    Nodes parts;
    const std::pair<FsGameCardPartition, const char*> partitions[] = { { FsGameCardPartition_Update, "update" }, { FsGameCardPartition_Normal, "normal" },
        { FsGameCardPartition_Secure, "secure" }, { FsGameCardPartition_Logo, "logo" } };
    for (const auto& partition : partitions) {
        const auto open = [handle, id = partition.first] {
            FsFileSystem fs;
            check(fsOpenGameCardFileSystem(&fs, &handle, id), "Cannot open this part of the cartridge");
            return fs;
        };
        try {
            FsFileSystem fs = open();
            fsFsClose(&fs);
            parts.push_back(fileSystemNode(partition.second, open));
        } catch (const Error& error) {
            job.problem(std::string(partition.second) + ": " + error.what());
        }
    }
    for (u32 area = 0; area < 2; area++) {
        const auto open = [handle, area] {
            const struct {
                FsGameCardHandle handle;
                u32 area;
            } in = { handle, area };
            FsStorage storage = {};
            check(serviceDispatchIn(fsGetServiceSession(), 30, in, .out_num_objects = 1, .out_objects = &storage.s), "Cannot open the raw data of the cartridge");
            return storage;
        };
        try {
            FsStorage storage = open();
            s64 size = 0;
            const Result sized = fsStorageGetSize(&storage, &size);
            fsStorageClose(&storage);
            check(sized, "Cannot read the size");
            parts.push_back(Node::file(area ? "raw_secure.bin" : "raw_normal.bin", size, [open] { return std::make_unique<StorageReader>(open()); }));
        } catch (const Error& error) {
            job.problem(std::string(area ? "raw_secure.bin: " : "raw_normal.bin: ") + error.what());
        }
    }
    if (parts.empty())
        throw Error("Nothing on the cartridge can be read");
    return Node::folder("Cartridge", std::move(parts));
}

/// Without the serial number and anything else that tells one console from another.
NodePtr report(Job& job)
{
    std::string text = "YADT " APP_VERSION " console report\nFirmware: " + firmwareVersion() + "\n";
    if (hosversionIsAtmosphere())
        text += "Atmosphere: yes\n";
    u64 own = 0;
    svcGetInfo(&own, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    text += "YADT runs in the place of: " + titleId(own) + "\nLoader's service from kaiHEN: "
        + (smGetServiceOverride(smEncodeName("fsp-ldr")) == INVALID_HANDLE ? "no" : "yes") + "\n";
    for (const auto place : { NcmStorageId_BuiltInSystem, NcmStorageId_BuiltInUser, NcmStorageId_SdCard }) {
        NcmContentStorage storage;
        if (R_FAILED(ncmOpenContentStorage(&storage, place)))
            continue;
        s64 total = 0, available = 0;
        ncmContentStorageGetTotalSpaceSize(&storage, &total);
        ncmContentStorageGetFreeSpaceSize(&storage, &available);
        ncmContentStorageClose(&storage);
        text += (place == NcmStorageId_BuiltInSystem ? "System storage: " : place == NcmStorageId_BuiltInUser ? "Console storage: " : "SD card: ") + sizeText(available)
            + " free of " + sizeText(total) + "\n";
    }
    text += "Games: " + std::to_string(listTitles(job).size()) + "\n";
    return Node::text("Console report.txt", text);
}

std::vector<u64> systemTitles(NcmContentMetaType type)
{
    NcmContentMetaDatabase database;
    check(ncmOpenContentMetaDatabase(&database, NcmStorageId_BuiltInSystem), "Cannot open the console's list of contents");
    std::vector<NcmContentMetaKey> keys(1024);
    s32 total = 0, count = 0;
    const Result result = ncmContentMetaDatabaseList(&database, &total, &count, keys.data(), keys.size(), type, 0, 0, ~0ULL, NcmContentInstallType_Full);
    ncmContentMetaDatabaseClose(&database);
    check(result, "Cannot list the firmware");
    std::vector<u64> ids;
    for (s32 i = 0; i < count; i++)
        ids.push_back(keys[i].id);
    std::sort(ids.begin(), ids.end());
    return ids;
}

} // namespace

NodePtr systemDataFolder()
{
    Nodes folders;
    for (const u64 id : systemTitles(NcmContentMetaType_SystemData))
        folders.push_back(Node::folder(titleId(id), [id] {
            const auto open = [id] {
                FsStorage storage;
                check(fsOpenDataStorageByDataId(&storage, id, NcmStorageId_BuiltInSystem), "Cannot open the system data");
                return storage;
            };
            FsStorage storage = open();
            s64 size = 0;
            const Result result = fsStorageGetSize(&storage, &size);
            fsStorageClose(&storage);
            check(result, "Cannot read the size");
            return openRomfs(Node::file("romfs.bin", size, [open] { return std::make_unique<StorageReader>(open()); }));
        }, false));
    return Node::folder("System data", std::move(folders));
}

NodePtr systemProgramsFolder()
{
    if (smGetServiceOverride(smEncodeName("fsp-ldr")) == INVALID_HANDLE)
        throw Error("The system's programs need the loader's service, which this start of YADT did not get from kaiHEN");
    Nodes folders;
    for (const u64 id : systemTitles(NcmContentMetaType_SystemProgram))
        folders.push_back(fileSystemNode(titleId(id), [id] {
            check(fsldrInitialize(), "Cannot open the loader's service");
            FsCodeInfo info;
            FsFileSystem fs;
            const Result result = fsldrOpenCodeFileSystem(&info, id, NcmStorageId_BuiltInSystem, "", FsContentAttributes_None, &fs);
            fsldrExit();
            check(result, "Cannot open the program");
            return fs;
        }));
    return Node::folder("System programs", std::move(folders));
}

NodePtr savesOf(u64 application, const std::string& name)
{
    const auto names = users();
    Nodes saves;
    for (const auto space : { FsSaveDataSpaceId_User, FsSaveDataSpaceId_SdUser }) {
        try {
            for (const auto& info : listSaves(space))
                if (info.application_id == application)
                    saves.push_back(saveNode(saveName(info, names), info));
        } catch (const Error& error) {
            logLine("Saves of " + titleId(application) + ": " + error.what());
        }
    }
    return saves.empty() ? nullptr : Node::folder(safeName(name, true) + " [" + titleId(application) + "] saves", std::move(saves));
}

std::vector<Extra> listExtras()
{
    const std::string personal = "This has personal data. Do not share it with others.";
    return {
        { "Save data", "Of all games and users. Read-only.", gameSaves, personal },
        { "System save data", "The settings and records of the system. Read-only; parts in use are left out.", systemSaves, personal },
        { "Album", "Screenshots and videos in the console and on the SD card.", album, "" },
        { "Cartridge", "All parts of the inserted cartridge, as files and raw.", cartridge, "" },
        { "Icons", "The HOME Menu icon of every game.", icons, "" },
        { "List of games", "IDs, versions and add-ons as a table.", titleList, "" },
        { "Play time", "Hours and number of starts for each game, as a table.", playTime, "" },
        { "User pictures", "The pictures of all users.", pictures, "" },
        { "System fonts", "The console's own fonts.", fonts, "" },
        { "System data, decrypted", "What the firmware's data titles hold.", [](Job&) { return systemDataFolder(); }, "" },
        { "System programs, decrypted", "The program files of the firmware.", [](Job&) { return systemProgramsFolder(); }, "" },
        { "Console report", "Firmware, storage and how YADT was started. Without the serial number.", report, "" },
    };
}

} // namespace yadt::console
