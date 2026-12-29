// SPDX-License-Identifier: GPL-3.0-or-later
#include "extras.hpp"

#include "../core/archive.hpp"
#include "../core/log.hpp"
#include "contents.hpp"
#include "firmware.hpp"
#include "readers.hpp"

#include <algorithm>
#include <map>
#include <sys/stat.h>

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
    const u8 in = space;
    OpenedSaveList reader = openWith<OpenedSaveList>(61, in, "Cannot list the save data"); // OpenSaveDataInfoReaderBySaveDataSpaceId
    std::vector<FsSaveDataInfo> saves;
    while (true) {
        FsSaveDataInfo infos[32];
        s64 count = 0;
        check(fsSaveDataInfoReaderRead(reader.get(), infos, 32, &count), "Cannot read the list of save data");
        if (count <= 0)
            return saves;
        saves.insert(saves.end(), infos, infos + count);
    }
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
        const struct {
            u8 space;
            u8 padding[7];
            FsSaveDataAttribute attribute;
        } in = { static_cast<u8>(space), {}, attribute };
        // OpenReadOnlySaveDataFileSystem. It does not know the system's own saves; the command for
        // those (OpenSaveDataFileSystemBySystemSaveDataId) is used for reading only, too.
        return openWith<OpenedFiles>(attribute.save_data_type == FsSaveDataType_System ? 52 : 53, in, "Cannot open the save data");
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
    const auto add = [&](const std::string& name, const std::string& folder, const std::function<OpenedFiles()>& open) {
        try {
            const NodePtr node = fileSystemNode(name, open, folder);
            node->children(); // So that a problem shows now.
            folders.push_back(node);
        } catch (const Error& error) {
            job.problem(name + ": " + error.what());
        }
    };
    const auto asAlbum = [](u32 place) {
        return [place] { return openWith<OpenedFiles>(100, place, "Cannot open the album"); }; // OpenImageDirectoryFileSystem
    };
    add("Console", "", asAlbum(FsImageDirectoryId_Nand));
    // On the SD card, the album is a folder like any other.
    struct stat info;
    if (!stat("sdmc:/Nintendo/Album", &info))
        add("SD card", "/Nintendo/Album", [] {
            FsFileSystem fs;
            check(fsOpenSdCardFileSystem(&fs), "Cannot open the SD card");
            return OpenedFiles(fs);
        });
    else
        add("SD card", "", asAlbum(FsImageDirectoryId_Sd));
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

/// The number that the system knows the inserted cartridge by at the moment. Opening another part of
/// the cartridge can change it, so ask each time.
///
/// The Switch 2 does not have the Switch 1's commands for the slot any more, and hangs up on them.
/// Its new ones are known from tegra_slopemu and Ozone.
u32 cartridgeHandle()
{
    const std::string problem = "Cannot reach the cartridge slot";
    OpenedDevice device = openWith<OpenedDevice>(400, problem); // OpenDeviceOperator
    const u8 cartridgeSlot = 3;
    FsDeviceOperator raw = {};
    check(serviceDispatchIn(&device.get()->s, 800, cartridgeSlot, .out_num_objects = 1, .out_objects = &raw.s), problem); // OpenStorageDeviceManager
    OpenedDevice slot(raw);
    u8 inserted = 0;
    check(serviceDispatchOut(&slot.get()->s, 0, inserted), problem); // IsInserted
    if (!(inserted & 1))
        throw Error("No cartridge is inserted");

    raw = {};
    check(serviceDispatch(&slot.get()->s, 10, .out_num_objects = 1, .out_objects = &raw.s), problem); // OpenOperator
    OpenedDevice operations(raw);
    const auto read = [&operations](u32& handle) {
        const u32 getHandle = 2;
        s64 size = 0;
        return serviceDispatchInOut(&operations.get()->s, 10, getHandle, size, // OperateOut
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out | SfBufferAttr_HipcMapTransferAllowsNonSecure },
            .buffers = { { &handle, sizeof(handle) } },
        );
    };
    u32 handle = 0;
    Result result = read(handle);
    if (R_FAILED(result)) {
        const u32 prepare = 4; // The system itself does this first.
        serviceDispatchIn(&operations.get()->s, 0, prepare); // Operate
        result = read(handle);
    }
    check(result, "Cannot read the cartridge");
    return handle;
}

NodePtr cartridge(Job& job)
{
    cartridgeHandle(); // Tells now if there is none.
    Nodes parts;
    const auto addFiles = [&](FsGameCardPartition partition, const std::string& name) {
        const auto open = [partition] {
            const struct {
                u32 handle, partition;
            } in = { cartridgeHandle(), static_cast<u32>(partition) };
            return openWith<OpenedFiles>(31, in, "Cannot open this part of the cartridge"); // OpenGameCardFileSystem
        };
        try {
            open();
            parts.push_back(fileSystemNode(name, open));
        } catch (const Error& error) {
            job.problem(name + ": " + error.what());
        }
    };
    const auto addRaw = [&](u32 area, const std::string& name) {
        try {
            parts.push_back(dataNode(name, [area] {
                const struct {
                    u32 handle, area;
                } in = { cartridgeHandle(), area };
                return openWith<OpenedData>(30, in, "Cannot open the raw data of the cartridge"); // OpenGameCardStorage
            }));
        } catch (const Error& error) {
            job.problem(name + ": " + error.what());
        }
    };
    addFiles(FsGameCardPartition_Update, "update");
    addFiles(FsGameCardPartition_Normal, "normal");
    addFiles(FsGameCardPartition_Logo, "logo");
    addRaw(0, "raw_normal.bin");
    // Last, because games are in this area, and the cartridge stays switched to the one that was read last.
    addFiles(FsGameCardPartition_Secure, "secure");
    addRaw(1, "raw_secure.bin");
    if (parts.empty())
        throw Error(job.problems().back());
    return Node::folder("Cartridge", std::move(parts));
}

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

} // namespace

NodePtr systemDataFolder()
{
    Nodes folders;
    for (const auto& title : systemTitles(NcmContentMetaType_SystemData))
        folders.push_back(Node::folder(titleId(title.id), [id = title.id] {
            return openRomfs(dataNode("romfs.bin", [id] { return openDataTitle(id, NcmStorageId_BuiltInSystem, "Cannot open the system data"); }));
        }, false));
    return Node::folder("System data", std::move(folders));
}

NodePtr systemProgramsFolder()
{
    Nodes folders;
    for (const auto& title : systemTitles(NcmContentMetaType_SystemProgram))
        folders.push_back(fileSystemNode(titleId(title.id),
            [title] { return openProgram(title.id, NcmStorageId_BuiltInSystem, title.attributes, "Cannot open the program"); }));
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
    const auto saves = [](std::vector<FsSaveDataSpaceId> spaces) {
        return [spaces](const Job&) {
            u64 size = 0;
            for (const auto space : spaces) {
                try {
                    for (const auto& info : listSaves(space))
                        size += info.size;
                } catch (const Error& error) { // Dumping it says so, too.
                    logLine(error.what());
                }
            }
            return size;
        };
    };
    const auto system = [](NcmContentMetaType type) {
        return [type](const Job& job) {
            u64 size = 0;
            for (const auto& title : storedTitles(NcmStorageId_BuiltInSystem, job))
                size += title.key.type == type ? title.size : 0;
            return size;
        };
    };
    const auto cartridgeSize = [](const Job& job) {
        cartridgeHandle(); // Without a cartridge there is nothing to dump.
        u64 size = 0;
        try {
            for (const auto& title : storedTitles(NcmStorageId_GameCard, job))
                size += title.size;
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) { // It can still be dumped.
            logLine(error.what());
        }
        return 2 * size; // As files and raw.
    };
    return {
        { "Save data", "Of all games and users. Read-only.", gameSaves, personal, saves({ FsSaveDataSpaceId_User, FsSaveDataSpaceId_SdUser }) },
        { "System save data", "The settings and records of the system. Read-only; parts in use are left out.", systemSaves, personal, saves({ FsSaveDataSpaceId_System }) },
        { "Album", "Screenshots and videos in the console and on the SD card.", album, "" },
        { "Cartridge", "All parts of the inserted cartridge, as files and raw.", cartridge,
            "This switches the cartridge to raw reading. If a game on it does not start afterwards, take the cartridge out and put it in again.", cartridgeSize, true },
        { "Icons", "The HOME Menu icon of every game.", icons, "" },
        { "List of games", "IDs, versions and add-ons as a table.", titleList, "" },
        { "Play time", "Hours and number of starts for each game, as a table.", playTime, "" },
        { "User pictures", "The pictures of all users.", pictures, "" },
        { "System fonts", "The console's own fonts.", fonts, "" },
        { "System data, decrypted", "What the firmware's data titles hold.", [](Job&) { return systemDataFolder(); }, "", system(NcmContentMetaType_SystemData) },
        { "System programs, decrypted", "The program files of the firmware.", [](Job&) { return systemProgramsFolder(); }, "", system(NcmContentMetaType_SystemProgram) },
        { "Console report", "Firmware, storage and how YADT was started. Without the serial number.", report, "" },
    };
}

} // namespace yadt::console
