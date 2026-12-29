// SPDX-License-Identifier: GPL-3.0-or-later
//
// That a console's own system can send and receive updates this way, and which calls it takes, is
// from ShareBridge (https://github.com/Cristonimus/ShareBridge), Copyright (c) 2026 Cristonimus,
// MIT License: see licenses/ShareBridge.txt.
#include "updates.hpp"

#include "../core/log.hpp"
#include "readers.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace yadt::console {

namespace {

constexpr u64 CancelWait = 10000000000; // 10 s
constexpr u32 LatestAttribute = 2;
constexpr u8 HasSwitch2Version = 0x08;

/// Keeps the system from starting transfers of its own, which would end ours (2016-0892).
class Stopper {
public:
    Stopper() : result_(nsGetRequestServerStopper(&stopper_))
    {
        if (R_FAILED(result_))
            logLine("The system's own downloads cannot be held: " + resultText(result_));
    }
    ~Stopper()
    {
        if (R_SUCCEEDED(result_))
            nsRequestServerStopperClose(&stopper_);
    }
    Stopper(const Stopper&) = delete;
    Stopper& operator=(const Stopper&) = delete;
private:
    NsRequestServerStopper stopper_ = {};
    Result result_;
};

/// A task of the system. Cancels it at the end, if it still runs, and waits until it is over.
class Task {
public:
    Task() = default;
    ~Task()
    {
        if (!started)
            return;
        if (R_FAILED(asyncResultWait(&async, 0))) {
            asyncResultCancel(&async);
            asyncResultWait(&async, CancelWait);
        }
        asyncResultClose(&async);
    }
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    /// Whether it is over. Throws an Error when it failed.
    bool finished(const std::string& what)
    {
        const Result result = asyncResultWait(&async, 0);
        if (result == KERNELRESULT(TimedOut))
            return false;
        yadt::console::check(result, what);
        yadt::console::check(asyncResultGet(&async), what);
        return true;
    }
    AsyncResult async = {};
    bool started = false;
};

std::string fileId(const NcmContentId& id) { return hex(&id, sizeof(id)); }

} // namespace

UpdateInfo installedUpdate(u64 application, const std::string& name)
{
    UpdateInfo update;
    update.application = application;
    update.id = application | 0x800;
    update.name = name;
    for (const auto place : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser }) {
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, place)))
            continue;
        NcmContentMetaKey key = {};
        NcmContentInfo infos[64];
        s32 count = 0;
        Result result = ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &key, update.id);
        // The same update can be on the card and in the console; the newer one counts.
        const bool newer = R_SUCCEEDED(result) && key.type == NcmContentMetaType_Patch && (!update.meta.size || key.version > update.version);
        if (newer)
            result = ncmContentMetaDatabaseListContentInfo(&database, &count, infos, 64, &key, 0);
        u32 required = 0;
        if (newer && R_SUCCEEDED(result))
            ncmContentMetaDatabaseGetRequiredSystemVersion(&database, &required, &key);
        ncmContentMetaDatabaseClose(&database);
        if (!newer || R_FAILED(result))
            continue;

        update.version = key.version;
        update.requiredSystem = required;
        update.contents.clear();
        update.rights.clear();
        NcmContentStorage storage;
        const bool opened = R_SUCCEEDED(ncmOpenContentStorage(&storage, place));
        for (s32 i = 0; i < count; i++) {
            UpdateContent content;
            std::memcpy(content.id.data(), &infos[i].content_id, 16);
            ncmContentInfoSizeToU64(&infos[i], &content.size);
            content.type = infos[i].content_type;
            if (content.type == NcmContentType_Meta)
                update.meta = content;
            else
                update.contents.push_back(content);
            NcmRightsId rights = {};
            const auto attributes = static_cast<FsContentAttributes>(infos[i].attr & FsContentAttributes_All);
            if (opened && R_SUCCEEDED(ncmContentStorageGetRightsIdFromContentId(&storage, &rights, &infos[i].content_id, attributes))) {
                ContentId id;
                std::memcpy(id.data(), &rights, 16);
                if (id != ContentId {} && std::find(update.rights.begin(), update.rights.end(), id) == update.rights.end())
                    update.rights.push_back(id);
            }
        }
        if (opened) {
            u8 header[0x210] = {};
            NcmContentId meta;
            std::memcpy(&meta, update.meta.id.data(), 16);
            if (R_SUCCEEDED(ncmContentStorageReadContentIdFile(&storage, header, sizeof(header), &meta, 0)))
                update.switch2 = !std::memcmp(header + 0x200, "NHR0", 4);
            else
                logLine("Cannot read " + fileId(meta) + ": whether the update is for Switch 2 is unknown");
            ncmContentStorageClose(&storage);
        }
    }
    if (!update.meta.size)
        throw Error("No update of this game is installed");
    return update;
}

struct UpdateShare::State {
    Stopper stopper;
    Task task;
};

UpdateShare::UpdateShare(u64 application, u32 peer) : state_(std::make_unique<State>())
{
    std::vector<NsApplicationDeliveryInfo> records(8);
    std::vector<NcmContentMetaKey> keys(8);
    s32 count = 0, keyCount = 0;
    console::check(nsGetApplicationDeliveryInfo(records.data(), records.size(), application, LatestAttribute, &count), "The system does not share this game");
    // Takes one record: the one of the game itself.
    console::check(nsListContentMetaKeyToDeliverApplication(keys.data(), keys.size(), 0, records.data(), count, &keyCount), "The system has no update to share");
    if (keyCount < 1 || keys[0].id != (application | 0x800))
        throw Error("The system has no update to share for this game");
    console::check(nsRequestSendApplication(&state_->task.async, peer, Port, application, keys.data(), keyCount), "The system does not start sharing");
    state_->task.started = true;
}

UpdateShare::~UpdateShare() = default;

void UpdateShare::check() const { state_->task.finished("The system stopped sharing the update"); }

namespace {
class SystemLink : public UpdateLink {
public:
    SystemLink(u64 application, u32 address) : share_(application, address)
    {
        // It takes a moment until the system listens.
        for (int tries = 0;; tries++) {
            share_.check();
            try {
                socket_ = Socket::connect(address, UpdateShare::Port, nullptr, 5);
                return;
            } catch (const Error&) {
                if (tries == 40)
                    throw;
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
        }
    }
    Socket& socket() override { return socket_; }
private:
    UpdateShare share_; ///< Outlives the connection.
    Socket socket_;
};
} // namespace

ConnectUpdate connectToSystem(u64 application)
{
    return [application]() -> std::unique_ptr<UpdateLink> {
        u32 address = 0;
        check(nifmGetCurrentIpAddress(&address), "The console needs a network connection for this, although nothing leaves it");
        return std::make_unique<SystemLink>(application, address);
    };
}

std::string installProblem(const UpdateInfo& update)
{
    if (!update.requiredSystem)
        return "The file does not say which firmware the update needs. If it needs a newer one than this console has, the game will not start any more.";
    SetSysFirmwareVersion version = {};
    Result result = setsysInitialize();
    if (R_SUCCEEDED(result)) {
        result = setsysGetFirmwareVersion(&version);
        setsysExit();
    }
    if (R_FAILED(result))
        return "The console does not tell its firmware version, so nobody knows whether the update can run on it.";
    const u32 required = update.requiredSystem;
    const u32 have = version.major << 26 | version.minor << 20 | version.micro << 16;
    if ((required & 0xffff0000) > have)
        return "This update needs firmware " + std::to_string(required >> 26) + "." + std::to_string(required >> 20 & 0x3f) + "."
            + std::to_string(required >> 16 & 0xf) + ", and the console has " + version.display_version + ". The game would not start any more.";

    // A game with a separate version for Switch 2 does not take the update of the Switch 1 version.
    bool found = false;
    for (const auto place : { NcmStorageId_GameCard, NcmStorageId_SdCard, NcmStorageId_BuiltInUser }) {
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, place)))
            continue;
        NcmContentMetaKey key = {};
        u8 attributes = 0;
        if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &key, update.application))) {
            found = true;
            ncmContentMetaDatabaseGetAttributes(&database, &key, &attributes);
        }
        NcmContentMetaKey installed = {};
        const bool newer = R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &installed, update.id)) && installed.version >= update.version;
        ncmContentMetaDatabaseClose(&database);
        if (newer)
            return "The console already has this update or a newer one (v" + std::to_string(installed.version) + ").";
        if (attributes & HasSwitch2Version && !update.switch2)
            return "This is the update of the Switch 1 version, but the game on this console has a Switch 2 version of its own.";
    }
    if (!found)
        return "The game that this update belongs to is not on this console, or its cartridge is not inserted.";
    return "";
}

void installUpdate(const UpdatePackage& package, Job& job)
{
    const UpdateInfo& update = package.info();
    job.say("Checking the update file");
    package.verify(job);
    job.check();

    u32 address = 0;
    check(nifmGetCurrentIpAddress(&address), "The console needs a network connection for this, although nothing leaves it");
    Traffic traffic;
    Server server;
    std::atomic<bool> failed { false };
    server.start(0, 2, [&](Socket& socket) {
        if (socket.peer() != address)
            return; // Only this console's own system.
        try {
            package.serve(socket, traffic);
        } catch (const Cancelled&) {
            throw;
        } catch (const Error&) {
            failed = true;
            throw;
        }
    });

    const Stopper stopper;
    Task task;
    Service manager;
    check(nsGetApplicationManagerInterface(&manager), "The system's game manager is not available");
    const struct {
        u8 storage;
        u8 padding;
        u16 port;
        u32 address;
        u64 application;
    } in = { NcmStorageId_Any, 0, server.port(), address, update.application };
    NcmContentMetaKey key = {};
    key.id = update.id;
    key.version = update.version;
    key.type = NcmContentMetaType_Patch;
    Handle event = INVALID_HANDLE;
    const Result result = serviceDispatchIn(&manager, 2010, in,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { &key, sizeof(key) } },
        .out_num_objects = 1,
        .out_objects = &task.async.s,
        .out_handle_attrs = { SfOutHandleAttr_HipcCopy },
        .out_handles = &event,
    );
    serviceClose(&manager);
    check(result, "The system does not take the update");
    eventLoadRemote(&task.async.event, event, false);
    task.started = true;

    job.say("The system is installing the update");
    job.done = 0;
    job.total = package.size();
    while (!task.finished("The system did not install the update")) {
        job.check();
        NsReceiveApplicationProgress progress = {};
        if (R_SUCCEEDED(nsGetReceiveApplicationProgress(update.application, &progress)) && progress.total_size > 0) {
            job.total = progress.total_size;
            job.done = std::min(progress.current_size, progress.total_size);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (failed)
        logLine("The system took the update although one of its connections failed");
    check(nsCommitReceiveApplication(update.application), "The system did not finish the update");
    job.done = job.total.load();
    logLine("Installed " + updateFileName(update));
}

} // namespace yadt::console
