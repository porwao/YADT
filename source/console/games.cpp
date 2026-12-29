// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which ways lead to a game's files on a Switch 2 is known from KaiDump and from kaiHEN. The code
// here is written anew.
#include "games.hpp"

#include "../core/log.hpp"
#include "../core/nacp.hpp"
#include "readers.hpp"

#include <algorithm>
#include <map>
#include <sys/stat.h>

namespace yadt::console {

namespace {

/// The RomFS of a program. libounce has no name for this type.
constexpr auto ProgramData = static_cast<FsFileSystemType>(1);

struct Content {
    NcmContentInfo info = {};
    NcmStorageId place = NcmStorageId_None;
    char path[FS_MAX_PATH] = {};
    u64 program = 0;
    u8 attributes() const { return info.attr & FsContentAttributes_All; }
};

struct Meta {
    NcmContentMetaKey key = {};
    NcmStorageId place = NcmStorageId_None;
    std::vector<Content> contents;
    explicit operator bool() const { return place != NcmStorageId_None; }
    const Content* find(u8 type, u8 offset) const
    {
        for (const auto& content : contents)
            if (content.info.content_type == type && content.info.id_offset == offset)
                return &content;
        return nullptr;
    }
};

const NcmStorageId places[] = { NcmStorageId_GameCard, NcmStorageId_SdCard, NcmStorageId_BuiltInUser };

/// The newest version of a game, update or add-on that is on this console.
Meta findMeta(u64 id)
{
    Meta found;
    for (const auto place : places) {
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, place)))
            continue;
        NcmContentMetaKey key = {};
        if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &key, id)) && (!found || key.version > found.key.version)) {
            NcmContentInfo infos[64];
            s32 count = 0;
            if (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&database, &count, infos, 64, &key, 0))) {
                found.key = key;
                found.place = place;
                found.contents.clear();
                for (s32 i = 0; i < count; i++) {
                    Content content;
                    content.info = infos[i];
                    content.place = place;
                    found.contents.push_back(content);
                }
            }
        }
        ncmContentMetaDatabaseClose(&database);
    }
    NcmContentStorage storage;
    if (found && R_SUCCEEDED(ncmOpenContentStorage(&storage, found.place))) {
        for (auto& content : found.contents) {
            ncmContentStorageGetPath(&storage, content.path, sizeof(content.path), &content.info.content_id);
            if (R_FAILED(ncmContentStorageGetProgramId(&storage, &content.program, &content.info.content_id, static_cast<FsContentAttributes>(content.attributes()))))
                content.program = (id & ~0xfffULL) + content.info.id_offset;
        }
        ncmContentStorageClose(&storage);
    }
    return found;
}

/// The raw data of a content. libounce has no function for this call of the file system service.
FsStorage openStorage(const Content& content, FsFileSystemType type)
{
    const struct {
        u8 attributes;
        u8 padding[3];
        u32 type;
    } in = { content.attributes(), {}, static_cast<u32>(type) };
    Service* session = fsGetServiceSession();
    serviceAssumeDomain(session);
    FsStorage storage = {};
    check(serviceDispatchIn(session, 206, in,
        .buffer_attrs = { SfBufferAttr_HipcPointer | SfBufferAttr_In },
        .buffers = { { content.path, sizeof(content.path) } },
        .out_num_objects = 1,
        .out_objects = &storage.s,
    ), "Cannot open the files");
    return storage;
}

NodePtr storageNode(const std::string& name, const std::function<FsStorage()>& open)
{
    FsStorage storage = open();
    s64 size = 0;
    const Result result = fsStorageGetSize(&storage, &size);
    fsStorageClose(&storage);
    check(result, "Cannot read the size");
    return Node::file(name, size, [open] { return std::make_unique<StorageReader>(open()); });
}

/// Tells the console's path service for a moment that a program is in another file, and puts back
/// what was there. Nothing is stored: this is the service's memory only.
class Registration {
public:
    Registration(u64 program, const Content& content) : program_(program)
    {
        check(lrInitialize(), "Cannot open the path service");
        Result result = lrOpenRegisteredLocationResolver(&resolver_);
        if (R_SUCCEEDED(result)) {
            open_ = true;
            had_ = R_SUCCEEDED(resolve());
            result = put(content.path, content.attributes());
        }
        if (R_FAILED(result)) {
            close();
            check(result, "Cannot tell the console where the program is");
        }
        set_ = true;
    }
    ~Registration() { close(); }
    Registration(const Registration&) = delete;
    Registration& operator=(const Registration&) = delete;
private:
    Result resolve()
    {
        return serviceDispatchInOut(&resolver_.s, 0, program_, before_.attributes,
            .buffer_attrs = { SfBufferAttr_FixedSize | SfBufferAttr_HipcPointer | SfBufferAttr_Out },
            .buffers = { { before_.path, sizeof(before_.path) } },
        );
    }
    Result put(const char* path, u8 attributes)
    {
        struct {
            u64 program, owner;
            u8 attributes[16];
        } in = { program_, program_, {} };
        in.attributes[0] = attributes;
        return serviceDispatchIn(&resolver_.s, 1, in,
            .buffer_attrs = { SfBufferAttr_FixedSize | SfBufferAttr_HipcPointer | SfBufferAttr_In },
            .buffers = { { path, FS_MAX_PATH } },
        );
    }
    void close()
    {
        if (open_) {
            const Result result = !set_ ? 0 : had_ ? put(before_.path, before_.attributes[0]) : serviceDispatchIn(&resolver_.s, 2, program_);
            if (R_FAILED(result))
                logLine("The path of " + titleId(program_) + " was not put back: " + resultText(result));
            serviceClose(&resolver_.s);
        }
        lrExit();
        open_ = false;
    }
    u64 program_;
    LrRegisteredLocationResolver resolver_ = {};
    struct {
        u8 attributes[16];
        char path[FS_MAX_PATH];
    } before_ = {};
    bool open_ = false, had_ = false, set_ = false;
};

/// The program files. The system decrypts them for its own loader, whose service kaiHEN lends out.
NodePtr openExefs(const Content& content, bool registered)
{
    if (smGetServiceOverride(smEncodeName("fsp-ldr")) == INVALID_HANDLE)
        throw Error("The program files (exefs) need the loader's service, which this start of YADT did not get from kaiHEN");
    const Content copy = content;
    const auto open = [copy, registered] {
        std::unique_ptr<Registration> registration;
        if (registered)
            registration = std::make_unique<Registration>(copy.program, copy);
        check(fsldrInitialize(), "Cannot open the loader's service");
        FsCodeInfo info;
        FsFileSystem fs;
        const Result result = fsldrOpenCodeFileSystem(&info, copy.program, copy.place, "", static_cast<FsContentAttributes>(copy.attributes()), &fs);
        fsldrExit();
        check(result, "Cannot open the program files (exefs)");
        return fs;
    };
    FsFileSystem fs = open(); // So that a problem shows now, and not in the middle of the dump.
    fsFsClose(&fs);
    return fileSystemNode("exefs", open);
}

NodePtr openFiles(const std::string& name, const Content& content, FsFileSystemType type)
{
    const Content copy = content;
    const auto open = [copy, type] {
        FsFileSystem fs;
        Result result = fsOpenFileSystemWithId(&fs, copy.program, type, copy.path, FsContentAttributes_All);
        if (R_FAILED(result))
            result = fsOpenFileSystemWithId(&fs, copy.program, type, copy.path, static_cast<FsContentAttributes>(copy.attributes()));
        check(result, "Cannot open the files");
        return fs;
    };
    FsFileSystem fs = open();
    fsFsClose(&fs);
    return fileSystemNode(name, open);
}

/// The program that kaiHEN started YADT in the place of.
u64 ownProgram()
{
    u64 id = 0;
    svcGetInfo(&id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    return id;
}

/// The files of game and update as one, as the running game sees them. The system gives them only to
/// the game itself, so YADT must run in its place.
FsStorage openOwnStorage(u64 program)
{
    static Service session = {};
    static bool ready = false;
    if (!ready) {
        Handle handle;
        check(smGetServiceOriginal(&handle, smEncodeName("fsp-srv")), "Cannot open the file system service");
        serviceCreate(&session, handle);
        const u64 pid = 0;
        const Result result = serviceDispatchIn(&session, 1, pid, .in_send_pid = true);
        if (R_FAILED(result)) {
            serviceClose(&session);
            check(result, "Cannot open the file system service");
        }
        ready = true; // Kept open: the storages belong to it.
    }
    FsStorage storage = {};
    const u8 index = program & 0xff;
    check(index ? serviceDispatchIn(&session, 205, index, .out_num_objects = 1, .out_objects = &storage.s)
                : serviceDispatch(&session, 200, .out_num_objects = 1, .out_objects = &storage.s), "Cannot open the files of game and update");
    return storage;
}

void readRomfs(Program& program, const Content* base, const Content* update)
{
    if (!update) {
        const Content copy = *base;
        program.romfs = storageNode("romfs.bin", [copy] { return openStorage(copy, ProgramData); });
        return;
    }
    if ((ownProgram() & ~0xfffULL) == (program.id & ~0xfffULL)) {
        const u64 id = program.id;
        program.romfs = storageNode("romfs.bin", [id] { return openOwnStorage(id); });
        return;
    }
    if (!base) { // Only the update has this program, so its files are complete.
        const Content copy = *update;
        program.romfs = storageNode("romfs.bin", [copy] { return openStorage(copy, ProgramData); });
        return;
    }
    const u64 id = program.id;
    const auto open = [id] {
        FsFileSystem fs;
        check(fsOpenFileSystemWithPatch(&fs, id, ProgramData), "Cannot open the files of game and update");
        return fs;
    };
    FsFileSystem fs = open();
    fsFsClose(&fs);
    program.romfsFiles = fileSystemNode("romfs", open);
}

/// What helps when the files of `program` with its update cannot be read.
std::string adviceFor(u64 program)
{
    if (program >> 56 == 4)
        return ". Starting kaiHEN through this very game, and YADT from there, makes its updated files readable";
    // The console joins update and game only while it runs, and kaiHEN runs in Switch 2 games only.
    return ". The update of a Switch 1 game cannot be read decrypted. Turn \"With update\" off for the base game, or save the update as NSP";
}

template <typename F>
void attempt(std::vector<std::string>& problems, const std::string& part, const std::string& advice, F run)
{
    try {
        run();
    } catch (const Error& error) {
        problems.push_back(part + ": " + error.what() + advice);
        logLine(problems.back());
    }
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

const Content* programContent(const Meta& meta, u64 id)
{
    for (const auto& content : meta.contents)
        if (content.info.content_type == NcmContentType_Program && content.program == id)
            return &content;
    return nullptr;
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
    for (const auto place : places) {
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
    game.version = update ? update.key.version : base.key.version;
    const std::string source = update ? "base game with update v" + std::to_string(update.key.version) : "base game v" + std::to_string(base.key.version);
    if (!choice.update && title.updateVersion)
        game.notes.push_back("Update v" + std::to_string(title.updateVersion) + " is installed, but the base game was chosen.");

    for (auto& program : findPrograms(base, update)) {
        job.check();
        if (!choice.programs.empty() && !choice.programs.count(program.id))
            continue;
        const Content* const first = programContent(base, program.id);
        const Content* const second = programContent(update, program.id);
        program.source = source;
        const std::string advice = second ? adviceFor(program.id) : "";
        attempt(program.problems, "exefs", advice, [&] { program.exefs = openExefs(second ? *second : *first, second || program.id != title.id); });
        attempt(program.problems, "romfs", advice, [&] { readRomfs(program, first, second); });
        const u8 offset = second ? second->info.id_offset : first->info.id_offset;
        const auto part = [&](u8 type) {
            const Content* content = update.find(type, offset);
            if (!content)
                content = base.find(type, offset);
            return content ? content : base.find(type, 0);
        };
        if (const Content* control = part(NcmContentType_Control))
            attempt(program.problems, "icon and name", "", [&] { program.control = openFiles("control", *control, FsFileSystemType_ContentControl)->children(); });
        // The logo at the start of the game is in a part of its own, which not every game has.
        try {
            program.extras.push_back(openFiles("logo", second ? *second : *first, FsFileSystemType_Logo));
        } catch (const Error& error) {
            logLine("No logo in " + titleId(program.id) + ": " + error.what());
        }
        if (const Content* manual = part(NcmContentType_HtmlDocument))
            attempt(program.problems, "manual", "", [&] { program.extras.push_back(openFiles("manual", *manual, FsFileSystemType_ContentManual)); });
        if (const Content* legal = part(NcmContentType_LegalInformation))
            attempt(program.problems, "legal information", "", [&] { program.extras.push_back(openFiles("legal", *legal, FsFileSystemType_ContentManual)); });
        game.programs.push_back(std::move(program));
    }

    for (const auto& installed : choice.addOns ? title.addOns : std::vector<InstalledAddOn>()) {
        job.check();
        AddOn addOn;
        addOn.id = installed.id;
        addOn.version = installed.version;
        addOn.name = title.name + " DLC " + std::to_string(installed.id & 0xfff);
        const Meta meta = findMeta(installed.id);
        addOn.source = "add-on v" + std::to_string(meta.key.version);
        attempt(addOn.problems, "data", "", [&] {
            const Content* const data = meta.find(NcmContentType_Data, 0);
            if (!data)
                throw Error("It has no data of its own; it only unlocks something in the game");
            const Content copy = *data;
            const u64 id = installed.id;
            try {
                addOn.romfs = storageNode("romfs.bin", [copy] { return openStorage(copy, FsFileSystemType_ContentData); });
            } catch (const Error& error) {
                logLine("DLC " + titleId(id) + " by its path: " + error.what());
                addOn.romfs = storageNode("romfs.bin", [id, copy] {
                    FsStorage storage;
                    check(fsOpenDataStorageByDataId(&storage, id, copy.place), "Cannot open the DLC");
                    return storage;
                });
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
