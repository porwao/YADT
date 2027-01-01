// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which ways lead to a game's files on a Switch 2 is known from KaiDump, from kaiHEN, and from NSD by
// Ben216k (https://github.com/Ben216k/NSD). The code here is written anew.
#include "game_files.hpp"

#include "../core/common.hpp"
#include "../core/log.hpp"
#include "licences.hpp"
#include "readers.hpp"

#include <cstring>
#include <mutex>
#include <set>

namespace yadt::console {

u64 Content::size() const
{
    u64 size = 0;
    ncmContentInfoSizeToU64(&info, &size);
    return size;
}

const Content* Meta::find(u8 type, u8 offset) const
{
    for (const auto& content : contents)
        if (content.info.content_type == type && content.info.id_offset == offset)
            return &content;
    return nullptr;
}

const Content* Meta::program(u64 id) const
{
    for (const auto& content : contents)
        if (content.info.content_type == NcmContentType_Program && content.program == id)
            return &content;
    return nullptr;
}

static Meta findIn(u64 id, const std::vector<NcmStorageId>& places)
{
    Meta found;
    for (const auto place : places) {
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, place)))
            continue;
        NcmContentMetaKey key = {};
        if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &key, id)) && (!found || key.version > found.key.version)) {
            std::vector<NcmContentInfo> infos(1024);
            s32 count = 0;
            if (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&database, &count, infos.data(), infos.size(), &key, 0))) {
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
            if (R_FAILED(ncmContentStorageGetRightsIdFromContentId(&storage, &content.rights, &content.info.content_id, static_cast<FsContentAttributes>(content.attributes()))))
                content.rights = {};
        }
        ncmContentStorageClose(&storage);
    }
    return found;
}

Meta findMeta(u64 id) { return findIn(id, { std::begin(GamePlaces), std::end(GamePlaces) }); }
Meta findSystemMeta(u64 id) { return findIn(id, { NcmStorageId_BuiltInSystem }); }

OpenedData openStorage(const Content& content, FsFileSystemType type)
{
    const struct {
        u8 attributes;
        u8 padding[3];
        u32 type;
    } in = { content.attributes(), {}, static_cast<u32>(type) };
    return openWith<OpenedData>(206, in, "Cannot open the files", content.path); // libounce has no name for this command.
}

namespace {

/// Tells the console's path service for a moment that a program is in another file, and puts back
/// what was there. Nothing is stored: this is the service's memory only.
class Registration {
public:
    Registration(const Content& content, u64 owner) : program_(content.program), owner_(owner)
    {
        check(lrInitialize(), "Cannot open the path service");
        Result result = lrOpenRegisteredLocationResolver(&resolver_);
        if (R_SUCCEEDED(result)) {
            open_ = true;
            result = resolve();
            had_ = R_SUCCEEDED(result);
            if (had_ || isNone(result)) {
                if (had_ && !std::strncmp(before_.path, content.path, sizeof(before_.path)))
                    return; // It is this one already.
                changed_ = true;
                result = put(content.path, content.attributes());
            }
        }
        if (R_FAILED(result)) {
            close();
            check(result, "Cannot tell the console where the program is");
        }
    }
    ~Registration() { close(); }
    Registration(const Registration&) = delete;
    Registration& operator=(const Registration&) = delete;
private:
    /// The service knows no place for the program. After any other answer it is unknown what to put back.
    static bool isNone(Result result)
    {
        const u32 code = result & 0x3fffff;
        return code == 0x408 || code == 0xa08 || code == 0xc08 || code == 0x1408;
    }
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
        } in = { program_, owner_, {} };
        in.attributes[0] = attributes;
        return serviceDispatchIn(&resolver_.s, 1, in,
            .buffer_attrs = { SfBufferAttr_FixedSize | SfBufferAttr_HipcPointer | SfBufferAttr_In },
            .buffers = { { path, FS_MAX_PATH } },
        );
    }
    void close()
    {
        if (open_) {
            Result result = 0;
            for (int tries = 0; changed_ && tries < 3 && (!tries || R_FAILED(result)); tries++)
                result = had_ ? put(before_.path, before_.attributes[0]) : serviceDispatchIn(&resolver_.s, 2, program_);
            if (R_FAILED(result))
                logLine("The path of " + titleId(program_) + " was not put back: " + resultText(result));
            serviceClose(&resolver_.s);
        }
        lrExit();
        open_ = false;
    }
    u64 program_, owner_;
    LrRegisteredLocationResolver resolver_ = {};
    struct {
        u8 attributes[16];
        char path[FS_MAX_PATH];
    } before_ = {};
    bool open_ = false, had_ = false, changed_ = false;
};

} // namespace

NodePtr openExefs(const Content& content, const Owner& owner, Bytes* codeInfo)
{
    const Content copy = content;
    const auto info = std::make_shared<Bytes>();
    const auto open = [copy, owner, info] {
        static std::mutex mutex; // The path service knows one place for each program at a time.
        const std::lock_guard<std::mutex> lock(mutex);
        const Registration registration(copy, owner.application);
        return openProgram(copy.program, owner.place, copy.attributes(), "Cannot open the program files (exefs)", info.get());
    };
    const NodePtr node = fileSystemNode("exefs", open);
    node->children(); // So that a problem shows now, and not in the middle of the dump.
    if (codeInfo)
        *codeInfo = *info;
    return node;
}

NodePtr openFiles(const std::string& name, const Content& content, FsFileSystemType type)
{
    const Content copy = content;
    const auto open = [copy, type] {
        const auto with = [&](u8 attributes) {
            const struct {
                u8 attributes;
                u8 padding[3];
                u32 type;
                u64 program;
            } in = { attributes, {}, static_cast<u32>(type), copy.program };
            return openWith<OpenedFiles>(10, in, "Cannot open the files", copy.path); // OpenFileSystemWithId
        };
        try {
            return with(FsContentAttributes_All);
        } catch (const Error&) {
            return with(copy.attributes());
        }
    };
    open();
    return fileSystemNode(name, open);
}

/// The program that kaiHEN started YADT in the place of.
static u64 ownProgram()
{
    u64 id = 0;
    svcGetInfo(&id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    return id;
}

/// Without the first two digits, which say for which console a program is.
static bool sameGame(u64 a, u64 b) { return !((a ^ b) & 0x00fffffffffff000); }

bool runsAs(u64 application) { return sameGame(ownProgram(), application); }

static s64 sizeOf(OpenedData data)
{
    s64 size = 0;
    check(fsStorageGetSize(data.get(), &size), "Cannot read the size");
    return size;
}

bool joins(const Content& update)
{
    const u64 own = ownProgram();
    if (update.program == own)
        return true;
    // The system tells the other programs of the running game apart only by their last two digits.
    if (!runsAs(update.program) || !((own ^ update.program) & 0xff))
        return false;
    try {
        const s64 size = sizeOf(openJoined(update.program));
        try {
            return size == sizeOf(openStorage(update, ProgramData)); // By itself, it has the size of the whole.
        } catch (const Error&) {
            return own >> 56 == update.program >> 56;
        }
    } catch (const Error& error) {
        logLine(titleId(update.program) + " with its update: " + error.what());
        return false;
    }
}

std::string joinAdvice(u64 program)
{
    return program >> 56 == 4 ? "Start kaiHEN through this very game, and YADT from there, to get all of it"
                              : "kaiHEN runs in Switch 2 games only, so nobody can read the updated data of a Switch 1 game yet";
}

/// A connection to the file system service as the game in whose place YADT runs.
static Service& ownSession()
{
    static std::mutex mutex;
    static Service session = {};
    static bool ready = false;
    const std::lock_guard<std::mutex> lock(mutex);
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
    return session;
}

OpenedData openJoined(u64 program)
{
    Service& session = ownSession();
    FsStorage storage = {};
    const u8 index = program & 0xff;
    check(index == (ownProgram() & 0xff) ? serviceDispatch(&session, 200, .out_num_objects = 1, .out_objects = &storage.s)
                                         : serviceDispatchIn(&session, 205, index, .out_num_objects = 1, .out_objects = &storage.s),
        "Cannot open the files of game and update");
    return storage;
}

void prepareAddOn(u64 addOn)
{
    Service service = {};
    if (R_FAILED(smGetService(&service, "aoc:u")))
        return;
    const struct {
        u32 index, padding;
        u64 pid;
    } in = { static_cast<u32>(addOn & 0xfff), 0, 0 };
    const Result result = serviceDispatchIn(&service, 7, in, .in_send_pid = true); // PrepareAddOnContent
    if (R_FAILED(result))
        logLine("DLC " + titleId(addOn) + " was not prepared: " + resultText(result));
    serviceClose(&service);
}

OpenedData openJoinedAddOn(u64 addOn)
{
    prepareAddOn(addOn);
    const struct {
        u8 place;
        u8 padding[7];
        u64 id;
    } in = { NcmStorageId_None, {}, addOn };
    FsStorage storage = {};
    check(serviceDispatchIn(&ownSession(), 202, in, .out_num_objects = 1, .out_objects = &storage.s), "Cannot open the DLC with its update");
    return storage;
}

NodePtr openJoinedManual(u64 program)
{
    check(nsInitialize(), "Cannot open the title service");
    Service documents = {};
    Result result = nsGetDocumentInterface(&documents);
    if (R_SUCCEEDED(result)) {
        const struct {
            u8 type;
            u8 padding[7];
            u64 program;
        } in = { NcmContentType_HtmlDocument, {}, program };
        result = serviceDispatchIn(&documents, 23, in); // ResolveApplicationContentPath
        serviceClose(&documents);
    }
    nsExit();
    check(result, "The console does not find the manual");
    const NodePtr node = fileSystemNode("manual", [program] {
        const struct {
            u32 type, padding;
            u64 program;
        } in = { FsFileSystemType_ContentManual, 0, program };
        return openWith<OpenedFiles>(7, in, "Cannot open the manual of game and update"); // OpenFileSystemWithPatch
    });
    node->children();
    return node;
}

bool loadLicences(const Meta& meta, u64 application)
{
    bool any = false;
    std::set<std::string> tried;
    for (const auto& content : meta.contents)
        if (tried.insert(hex(&content.rights.rights_id, sizeof(content.rights.rights_id))).second)
            any |= loadLicence(content.rights, application);
    return any;
}

void withLicences(const std::function<bool()>& licences, const std::function<void()>& run)
{
    try {
        run();
    } catch (const Error& error) {
        if ((error.code & 0x3fffff) != NoLicence || !licences())
            throw;
        run();
    }
}

} // namespace yadt::console
