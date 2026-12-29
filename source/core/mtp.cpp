// SPDX-License-Identifier: GPL-3.0-or-later
//
// The framing of USB transfers, with what it knows about the ways of Windows, Linux and macOS,
// follows OunceMTP (https://github.com/venustrikes/ouncemtp), Copyright (c) 2026 OunceMTP
// contributors, ISC License: see licenses/OunceMTP.txt.
#include "mtp.hpp"

#include "disk.hpp"
#include "log.hpp"
#include "output.hpp"

#include <algorithm>
#include <random>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
#include "../usb/transport.h"
}

namespace yadt {

namespace {

enum Operation : u16 {
    GetDeviceInfo = 0x1001, OpenSession = 0x1002, CloseSession = 0x1003, GetStorageIds = 0x1004, GetStorageInfo = 0x1005,
    GetNumObjects = 0x1006, GetObjectHandles = 0x1007, GetObjectInfo = 0x1008, GetObject = 0x1009, DeleteObject = 0x100b,
    SendObjectInfo = 0x100c, SendObject = 0x100d, GetDevicePropDesc = 0x1014, GetDevicePropValue = 0x1015,
    SetDevicePropValue = 0x1016, GetPartialObject = 0x101b, GetObjectPropsSupported = 0x9801, GetObjectPropDesc = 0x9802,
    GetObjectPropValue = 0x9803, SetObjectPropValue = 0x9804, GetObjectPropList = 0x9805, GetObjectReferences = 0x9810,
    SetObjectReferences = 0x9811, GetPartialObject64 = 0x95c1,
};

enum Response : u16 {
    Ok = 0x2001, GeneralError = 0x2002, SessionNotOpen = 0x2003, NotSupported = 0x2005, IncompleteTransfer = 0x2007,
    InvalidStorage = 0x2008, InvalidHandle = 0x2009, DevicePropNotSupported = 0x200a, StoreFull = 0x200c, WriteProtected = 0x200d,
    AccessDenied = 0x200f, NoValidObjectInfo = 0x2015, InvalidParent = 0x201a, InvalidParameter = 0x201d, ByGroupUnsupported = 0xa807,
    ByDepthUnsupported = 0xa808, PropNotSupported = 0xa80a,
};

enum Property : u16 {
    StorageId = 0xdc01, ObjectFormat = 0xdc02, Protection = 0xdc03, ObjectSize = 0xdc04, FileName = 0xdc07, DateModified = 0xdc09,
    ParentObject = 0xdc0b, PersistentId = 0xdc41, Name = 0xdc44,
};
const std::vector<u16> properties = { StorageId, ObjectFormat, Protection, ObjectSize, FileName, DateModified, ParentObject, PersistentId, Name };

constexpr u16 FriendlyName = 0xd402, FormatFile = 0x3000, FormatFolder = 0x3001;
constexpr u32 TreeStorage = 0x00010001, UpdateStorage = 0x00020001, All = 0xffffffff;
constexpr u32 BufferSize = 0x400000, CommandSize = 0x1000, Patience = 20000;
constexpr u64 Unknown = ~0ULL;

/// Ends the current operation: the PC cancelled, or the cable is out.
struct UsbError {
    int code;
};
void check(int code)
{
    if (code != TP_OK)
        throw UsbError { code };
}

/// Builds the lists that MTP answers with.
class Data {
public:
    Bytes bytes;
    void u8_(u8 value) { bytes.push_back(value); }
    void u16_(u16 value) { appendLe(bytes, value); }
    void u32_(u32 value) { appendLe(bytes, value); }
    void u64_(u64 value) { appendLe(bytes, value); }
    void array(const std::vector<u16>& values)
    {
        u32_(values.size());
        for (const u16 value : values)
            u16_(value);
    }
    void array(const std::vector<u32>& values)
    {
        u32_(values.size());
        for (const u32 value : values)
            u32_(value);
    }
    void text(const std::string& utf8)
    {
        std::vector<u16> units;
        for (std::size_t i = 0; i < utf8.size() && units.size() < 252;) {
            const u8 c = utf8[i];
            const int size = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            u32 value = size == 1 ? c : c & (0x7f >> size);
            for (int k = 1; k < size && i + k < utf8.size(); k++)
                value = value << 6 | (utf8[i + k] & 0x3f);
            i += size;
            if (value >= 0x10000) {
                units.push_back(0xd800 | (value - 0x10000) >> 10);
                units.push_back(0xdc00 | ((value - 0x10000) & 0x3ff));
            } else
                units.push_back(value);
        }
        if (units.empty())
            return u8_(0);
        u8_(units.size() + 1);
        for (const u16 unit : units)
            u16_(unit);
        u16_(0);
    }
};

std::string readText(const Bytes& data, std::size_t& at)
{
    if (at >= data.size())
        return "";
    const std::size_t count = data[at++];
    std::string out;
    for (std::size_t i = 0; i < count && at + 2 <= data.size(); i++, at += 2) {
        const u32 unit = getLe<u16>(&data[at]);
        if (!unit)
            continue;
        if (unit < 0x80)
            out += static_cast<char>(unit);
        else if (unit < 0x800)
            out += { static_cast<char>(0xc0 | unit >> 6), static_cast<char>(0x80 | (unit & 0x3f)) };
        else
            out += { static_cast<char>(0xe0 | unit >> 12), static_cast<char>(0x80 | (unit >> 6 & 0x3f)), static_cast<char>(0x80 | (unit & 0x3f)) };
    }
    return out;
}

struct Object {
    NodePtr node;
    u32 parent;
    u32 storage;
    bool listed = false;
    std::vector<u32> children;
};

struct Request {
    u16 code = 0;
    u32 id = 0;
    int count = 0;
    u32 p[5] = {};
};

struct Free {
    void operator()(u8* p) const { std::free(p); }
};
using Buffer = std::unique_ptr<u8, Free>;
Buffer makeBuffer(std::size_t size) { return Buffer(static_cast<u8*>(aligned_alloc(0x1000, size))); }

class Responder {
public:
    Responder(NodePtr root, std::string updates, std::function<void(const std::string&)> received, std::atomic<bool>& connected, Traffic& traffic)
        : root_(std::move(root)), updates_(std::move(updates)), received_(std::move(received)), connected_(connected), traffic_(traffic),
          command_(makeBuffer(CommandSize)), response_(makeBuffer(CommandSize))
    {
        for (auto& buffer : buffers_)
            buffer = makeBuffer(BufferSize);
        // Windows remembers objects by this ID, and shows old names if it comes back.
        std::random_device random;
        session_ = static_cast<u64>(random()) << 32 | random();
        reset();
    }

    void run()
    {
        while (true) {
            const int state = tp_wait_configured(250);
            if (state == TP_STOPPED)
                return;
            if (state != TP_OK) {
                disconnect();
                continue;
            }
            if (!connected_) {
                connected_ = true;
                logLine("USB: PC connected, " + std::to_string(tp_max_packet()) + " bytes per packet");
            }
            try {
                next();
            } catch (const UsbError& error) {
                tp_abort();
                posted_ = false;
                if (error.code == TP_STOPPED)
                    return;
                if (error.code == TP_DISCONNECTED)
                    disconnect();
                else
                    logLine("USB: transfer stopped by the PC");
            }
        }
    }

private:
    void disconnect()
    {
        if (posted_) {
            tp_abort();
            posted_ = false;
        }
        if (connected_)
            logLine("USB: PC disconnected");
        connected_ = false;
        open_ = false;
    }

    void reset()
    {
        objects_.clear();
        objects_.push_back({ root_, 0, TreeStorage, false, {} });
        updatesHandle_ = 0;
        if (!updates_.empty()) {
            updatesHandle_ = objects_.size();
            objects_.push_back({ diskNode("Updates to install", updates_), 0, UpdateStorage, false, {} });
        }
        pending_.clear();
    }

    /// Receives one command, runs it and answers.
    void next()
    {
        u32 size = 0;
        if (posted_) {
            posted_ = false;
            check(tp_read_end(&size, TP_NO_TIMEOUT));
        } else
            check(tp_read(command_.get(), CommandSize, &size, TP_NO_TIMEOUT));
        const u8* c = command_.get();
        const u32 length = size >= 12 ? getLe<u32>(c) : 0;
        if (length < 12 || length > size || getLe<u16>(c + 4) != 1)
            return; // An empty packet after an upload, or the rest of something cancelled.
        Request request;
        request.code = getLe<u16>(c + 6);
        request.id = getLe<u32>(c + 8);
        request.count = std::min<u32>((length - 12) / 4, 5);
        for (int i = 0; i < request.count; i++)
            request.p[i] = getLe<u32>(c + 12 + 4 * i);
        fullPacket_ = false;
        results_.clear();
        u16 code;
        try {
            code = handle(request);
        } catch (const Error& error) {
            logLine(std::string("USB: ") + error.what());
            code = GeneralError;
        }
        // After an upload that ends on a full packet, Windows and Linux send an empty one, and do not
        // read the answer before it is taken. So listen for the next command first.
        if (fullPacket_) {
            check(tp_read_begin(command_.get(), CommandSize));
            posted_ = true;
        }
        u8* r = response_.get();
        const u32 answer = 12 + 4 * results_.size();
        putLe<u32>(r, answer);
        putLe<u16>(r + 4, 3);
        putLe<u16>(r + 6, code);
        putLe<u32>(r + 8, request.id);
        for (std::size_t i = 0; i < results_.size(); i++)
            putLe<u32>(r + 12 + 4 * i, results_[i]);
        check(tp_write(r, answer, Patience));
    }

    // Sending

    /// Sends the data of an answer. `fill` puts the next bytes into the buffer; when it fails, the
    /// promised length is filled up with zeros, as the PC could not follow otherwise, and false returned.
    bool sendData(const Request& request, u64 size, const std::function<void(u8*, u32)>& fill)
    {
        const u64 total = size + 12;
        bool ok = true, first = true, busy = false;
        u32 sent = 0;
        for (int current = 0; first || size; current ^= 1) {
            u8* buffer = buffers_[current].get();
            u32 at = 0;
            if (first) {
                putLe<u32>(buffer, std::min<u64>(total, All));
                putLe<u16>(buffer + 4, 2);
                putLe<u16>(buffer + 6, request.code);
                putLe<u32>(buffer + 8, request.id);
                at = 12;
                first = false;
            }
            const u32 count = std::min<u64>(size, BufferSize - at);
            if (ok && count) {
                try {
                    fill(buffer + at, count);
                } catch (const Error& error) {
                    logLine(std::string("USB: ") + error.what());
                    ok = false;
                }
            }
            if (!ok)
                std::memset(buffer + at, 0, count);
            size -= count;
            if (busy)
                check(tp_write_end(&sent, Patience));
            check(tp_write_begin(buffer, at + count));
            busy = true;
        }
        check(tp_write_end(&sent, Patience));
        if (total % tp_max_packet() == 0)
            check(tp_write(buffers_[0].get(), 0, Patience));
        return ok;
    }

    u16 sendData(const Request& request, const Data& data)
    {
        const u8* p = data.bytes.data();
        sendData(request, data.bytes.size(), [&p](u8* to, u32 count) {
            std::memcpy(to, p, count);
            p += count;
        });
        return Ok;
    }

    u16 sendPart(const Request& request, u32 handle, u64 offset, u64 size)
    {
        const Object* object = get(handle);
        if (!object || object->node->isFolder())
            return InvalidHandle;
        const NodePtr node = object->node;
        offset = std::min(offset, node->size());
        size = std::min(size, node->size() - offset);
        traffic_.busyWith(node->name());
        // Programs read large files in many small parts: keep the file open between them.
        if (openHandle_ != handle || !reader_) {
            reader_.reset();
            reader_ = node->open();
            openHandle_ = handle;
        }
        const bool whole = !offset && size == node->size();
        const bool ok = sendData(request, size, [&](u8* to, u32 count) {
            reader_->read(offset, to, count);
            offset += count;
            traffic_.bytes += count;
        });
        if (!ok || whole)
            reader_.reset();
        if (whole && ok)
            traffic_.files++;
        results_ = { static_cast<u32>(size) };
        return ok ? Ok : GeneralError;
    }

    // Receiving

    /// Receives the data of a command. `announced`: the size of the file, if the PC told it.
    /// Returns false when `sink` failed; everything is taken from the PC all the same.
    bool receiveData(const Request& request, u64 announced, const std::function<void(const u8*, u32)>& sink)
    {
        enum { Known, UntilShort, Modulo } mode = UntilShort;
        const u32 packet = tp_max_packet();
        const auto round = [packet](u64 size) { return static_cast<u32>(std::min<u64>(alignUp(size, packet), BufferSize)); };
        u8 header[12];
        u32 have = 0;
        u64 expected = 0, got = 0;
        bool ok = true;
        // Without a known size one packet, so as not to read into the next command.
        u32 wanted = announced != Unknown ? round(announced + 12) : packet;
        check(tp_read_begin(buffers_[0].get(), wanted));
        for (int current = 0;; current ^= 1) {
            u32 size = 0;
            check(tp_read_end(&size, Patience));
            const bool isShort = size < wanted;
            const u8* data = buffers_[current].get();
            u32 at = 0;
            bool headerOnly = false;
            if (have < 12) {
                if (!size && !have) { // Left over from the command before.
                    check(tp_read_begin(buffers_[current ^ 1].get(), wanted));
                    continue;
                }
                at = std::min(12 - have, size);
                std::memcpy(header + have, data, at);
                have += at;
                if (have == 12) {
                    const u32 length = getLe<u32>(header);
                    if (getLe<u16>(header + 4) != 2)
                        throw UsbError { TP_ERROR };
                    // Files of 4 GiB and more: the length should say 0xffffffff. Windows says 11, which is
                    // that plus 12; Linux and macOS send the lower half of the true length.
                    if (length == All)
                        mode = UntilShort;
                    else if (request.code == SendObject && announced == Unknown)
                        mode = length == 11 ? UntilShort : Modulo;
                    else if (length >= 12) {
                        mode = Known;
                        expected = length - 12;
                    } else if (announced != Unknown && static_cast<u32>(announced + 12) == length) {
                        mode = Known;
                        expected = announced;
                    } else
                        throw UsbError { TP_ERROR };
                    headerOnly = at == size;
                }
            }
            u32 count = size - at;
            if (mode == Known && have == 12)
                count = std::min<u64>(count, expected - got);
            got += count;
            const bool done = have < 12 ? isShort : mode == Known ? got >= expected
                : mode == UntilShort ? isShort && !headerOnly : isShort && static_cast<u32>(got + 12) == getLe<u32>(header);
            if (!done) {
                wanted = mode == Known && have == 12 ? round(expected - got) : BufferSize;
                check(tp_read_begin(buffers_[current ^ 1].get(), wanted));
            }
            if (count && ok) {
                try {
                    sink(data + at, count);
                } catch (const Error& error) {
                    logLine(std::string("USB: ") + error.what());
                    ok = false;
                }
            }
            if (done) {
                fullPacket_ = size && !isShort;
                if (have < 12)
                    throw UsbError { TP_ERROR };
                return ok;
            }
        }
    }

    Bytes receiveList(const Request& request)
    {
        Bytes data;
        receiveData(request, Unknown, [&data](const u8* p, u32 size) {
            if (data.size() + size > 0x10000)
                throw Error("The PC sent too much");
            data.insert(data.end(), p, p + size);
        });
        return data;
    }

    // Objects

    Object* get(u32 handle)
    {
        return handle && handle < objects_.size() && handle != updatesHandle_ ? &objects_[handle] : nullptr;
    }

    /// The object whose children a request means. 0 and all ones stand for the top.
    u32 folderHandle(u32 storage, u32 handle, u16& error)
    {
        if (handle == 0 || handle == All) {
            if (storage == UpdateStorage && updatesHandle_)
                return updatesHandle_;
            if (storage != TreeStorage && storage != All && storage != 0) {
                error = InvalidStorage;
                return All;
            }
            return 0;
        }
        const Object* object = get(handle);
        if (!object || !object->node->isFolder()) {
            error = InvalidParent;
            return All;
        }
        return handle;
    }

    const std::vector<u32>& children(u32 handle)
    {
        if (!objects_[handle].listed) {
            const Nodes nodes = objects_[handle].node->children();
            std::vector<u32> list;
            for (const auto& node : nodes) {
                list.push_back(objects_.size());
                objects_.push_back({ node, handle, objects_[handle].storage, false, {} });
            }
            objects_[handle].children = std::move(list);
            objects_[handle].listed = true;
        }
        return objects_[handle].children;
    }

    u32 shownParent(const Object& object) const { return object.parent == updatesHandle_ ? 0 : object.parent; }

    static int typeOf(u16 property)
    {
        switch (property) {
            case ObjectFormat: case Protection: return 4;
            case StorageId: case ParentObject: return 6;
            case ObjectSize: return 8;
            case PersistentId: return 10;
            case FileName: case Name: case DateModified: return 0xffff;
        }
        return 0;
    }

    void putValue(Data& data, u32 handle, u16 property)
    {
        const Object& object = objects_[handle];
        switch (property) {
            case StorageId: data.u32_(object.storage); break;
            case ObjectFormat: data.u16_(object.node->isFolder() ? FormatFolder : FormatFile); break;
            case Protection: data.u16_(1); break;
            case ObjectSize: data.u64_(object.node->size()); break;
            case FileName: case Name: data.text(object.node->name()); break;
            case DateModified: data.text("20260101T000000"); break;
            case ParentObject: data.u32_(shownParent(object)); break;
            case PersistentId:
                data.u64_(handle);
                data.u64_(session_);
                break;
        }
    }

    // Commands

    u16 handle(const Request& request)
    {
        const u32* p = request.p;
        Data data;
        if (!open_ && request.code != GetDeviceInfo && request.code != OpenSession) {
            if (request.code == SendObjectInfo || request.code == SendObject)
                receiveData(request, Unknown, [](const u8*, u32) {});
            return SessionNotOpen;
        }
        switch (request.code) {
            case GetDeviceInfo: {
                data.u16_(100);
                data.u32_(6);
                data.u16_(100);
                data.text("microsoft.com: 1.0; android.com: 1.0;");
                data.u16_(0);
                std::vector<u16> operations = { GetDeviceInfo, OpenSession, CloseSession, GetStorageIds, GetStorageInfo, GetNumObjects,
                    GetObjectHandles, GetObjectInfo, GetObject, GetDevicePropDesc, GetDevicePropValue, GetPartialObject, GetObjectPropsSupported,
                    GetObjectPropDesc, GetObjectPropValue, GetObjectPropList, GetObjectReferences, GetPartialObject64 };
                if (updatesHandle_)
                    operations.insert(operations.end(), { SendObjectInfo, SendObject });
                data.array(operations);
                data.array(std::vector<u16>());
                data.array(std::vector<u16> { FriendlyName });
                data.array(std::vector<u16>());
                data.array(std::vector<u16> { FormatFile, FormatFolder });
                data.text("YADT");
                data.text("YADT");
                data.text("1.0");
                data.text(hex(&session_, sizeof(session_)));
                return sendData(request, data);
            }
            case OpenSession: // Also again: Windows does so when it lost track.
                if (!p[0])
                    return InvalidParameter;
                reset();
                reader_.reset();
                open_ = true;
                return Ok;
            case CloseSession:
                open_ = false;
                reader_.reset();
                return Ok;
            case GetStorageIds:
                data.array(updatesHandle_ ? std::vector<u32> { TreeStorage, UpdateStorage } : std::vector<u32> { TreeStorage });
                return sendData(request, data);
            case GetStorageInfo: {
                const bool updates = p[0] == UpdateStorage && updatesHandle_;
                if (p[0] != TreeStorage && !updates)
                    return InvalidStorage;
                data.u16_(updates ? 4 : 1);
                data.u16_(2);
                data.u16_(updates ? 0 : 1); // 1: read-only.
                data.u64_(1ULL << 40);
                data.u64_(updates ? 1ULL << 39 : 0);
                data.u32_(All);
                data.text(updates ? "Updates to install" : "Dumps");
                data.text("");
                return sendData(request, data);
            }
            case GetNumObjects:
            case GetObjectHandles: {
                u16 error = Ok;
                const u32 folder = folderHandle(p[0], p[2], error);
                if (error != Ok)
                    return error;
                std::vector<u32> list;
                for (const u32 child : children(folder))
                    if (!p[1] || p[1] == All || p[1] == (objects_[child].node->isFolder() ? FormatFolder : FormatFile))
                        list.push_back(child);
                if (request.code == GetNumObjects) {
                    results_ = { static_cast<u32>(list.size()) };
                    return Ok;
                }
                data.array(list);
                return sendData(request, data);
            }
            case GetObjectInfo: {
                const Object* object = get(p[0]);
                if (!object)
                    return InvalidHandle;
                const bool folder = object->node->isFolder();
                data.u32_(object->storage);
                data.u16_(folder ? FormatFolder : FormatFile);
                data.u16_(1);
                data.u32_(std::min<u64>(object->node->size(), All));
                data.u16_(0);
                for (int i = 0; i < 6; i++)
                    data.u32_(0);
                data.u32_(shownParent(*object));
                data.u16_(folder ? 1 : 0);
                data.u32_(0);
                data.u32_(0);
                data.text(object->node->name());
                data.text("20260101T000000");
                data.text("20260101T000000");
                data.text("");
                return sendData(request, data);
            }
            case GetObject: return sendPart(request, p[0], 0, Unknown);
            case GetPartialObject: return sendPart(request, p[0], p[1], p[2]);
            case GetPartialObject64: return sendPart(request, p[0], p[1] | static_cast<u64>(p[2]) << 32, p[3]);
            case SendObjectInfo: return announce(request);
            case SendObject: return store(request);
            case GetObjectPropsSupported:
                data.array(properties);
                return sendData(request, data);
            case GetObjectPropDesc: {
                const int type = typeOf(p[0]);
                if (!type)
                    return PropNotSupported;
                data.u16_(p[0]);
                data.u16_(type);
                data.u8_(0); // Cannot be changed.
                data.bytes.resize(data.bytes.size() + (type == 0xffff ? 1 : type == 10 ? 16 : type == 4 ? 2 : type == 6 ? 4 : 8));
                data.u32_(0);
                data.u8_(p[0] == DateModified ? 3 : 0);
                return sendData(request, data);
            }
            case GetObjectPropValue:
                if (!get(p[0]))
                    return InvalidHandle;
                if (!typeOf(p[1]))
                    return PropNotSupported;
                putValue(data, p[0], p[1]);
                return sendData(request, data);
            case GetObjectPropList: return listProperties(request);
            case GetObjectReferences:
                if (!get(p[0]))
                    return InvalidHandle;
                data.array(std::vector<u32>());
                return sendData(request, data);
            case GetDevicePropDesc:
            case GetDevicePropValue:
                if (p[0] != FriendlyName)
                    return DevicePropNotSupported;
                if (request.code == GetDevicePropDesc) {
                    data.u16_(FriendlyName);
                    data.u16_(0xffff);
                    data.u8_(0);
                    data.text("YADT");
                    data.text("YADT");
                    data.u8_(0);
                } else
                    data.text("YADT");
                return sendData(request, data);
            case SetDevicePropValue:
            case SetObjectPropValue:
            case SetObjectReferences:
                receiveList(request);
                return AccessDenied;
            case DeleteObject: return WriteProtected;
        }
        return NotSupported;
    }

    u16 listProperties(const Request& request)
    {
        const u32* p = request.p;
        if (!p[2])
            return ByGroupUnsupported;
        if (p[2] != All && !typeOf(p[2]))
            return PropNotSupported;
        // The PC then goes folder by folder, instead of having the whole console listed.
        if (p[4] > 1)
            return ByDepthUnsupported;
        std::vector<u32> handles;
        if (p[4] == 1) {
            if (p[0] && p[0] != All && !get(p[0]))
                return InvalidHandle;
            u16 error = Ok;
            const u32 folder = folderHandle(All, p[0], error);
            if (error == Ok)
                handles = children(folder);
            if (folder == 0 && updatesHandle_)
                handles.insert(handles.end(), children(updatesHandle_).begin(), children(updatesHandle_).end());
        } else if (p[0] && p[0] != All) {
            if (!get(p[0]))
                return InvalidHandle;
            handles = { p[0] };
        }
        Data data;
        u32 count = 0;
        data.u32_(0);
        for (const u32 handle : handles) {
            if (p[1] && p[1] != All && p[1] != (objects_[handle].node->isFolder() ? FormatFolder : FormatFile))
                continue;
            for (const u16 property : properties) {
                if (p[2] != All && p[2] != property)
                    continue;
                data.u32_(handle);
                data.u16_(property);
                data.u16_(typeOf(property));
                putValue(data, handle, property);
                count++;
            }
        }
        putLe<u32>(data.bytes.data(), count);
        return sendData(request, data);
    }

    /// The PC names the file that it is about to send.
    u16 announce(const Request& request)
    {
        const Bytes info = receiveList(request);
        pending_.clear();
        const u32 storage = request.p[0] ? request.p[0] : request.p[1] ? 0 : TreeStorage;
        if (!updatesHandle_ || storage != UpdateStorage || (request.p[1] && request.p[1] != All))
            return AccessDenied;
        if (info.size() < 53)
            return InvalidParameter;
        std::size_t at = 52;
        std::string name = safeName(readText(info, at), true);
        const bool nsp = name.size() > 4 && !name.compare(name.size() - 4, 4, ".nsp");
        if (getLe<u16>(&info[4]) == FormatFolder || !nsp)
            return AccessDenied; // Only updates.
        const u32 size = getLe<u32>(&info[8]);
        announced_ = size == All ? Unknown : size;
        pending_ = updates_ + "/" + name;
        pendingName_ = name;
        pendingHandle_ = objects_.size();
        // Its place; the file itself follows.
        objects_.push_back({ Node::file(name, announced_ == Unknown ? 0 : announced_, nullptr), updatesHandle_, UpdateStorage, false, {} });
        results_ = { UpdateStorage, All, pendingHandle_ };
        return Ok;
    }

    u16 store(const Request& request)
    {
        if (pending_.empty()) {
            receiveData(request, Unknown, [](const u8*, u32) {});
            return NoValidObjectInfo;
        }
        const std::string path = pending_;
        pending_.clear();
        traffic_.busyWith(pendingName_);
        std::unique_ptr<OutputFile> out;
        u64 at = 0;
        bool ok = false;
        try {
            out = std::make_unique<OutputFile>(path + ".part", 0);
        } catch (const Error& error) {
            logLine(std::string("USB: ") + error.what());
        }
        try {
            ok = receiveData(request, announced_, [&](const u8* data, u32 size) {
                if (!out)
                    throw Error("Cannot store the file");
                out->write(at, data, size);
                at += size;
                traffic_.bytes += size;
            });
            if (ok && announced_ != Unknown && at != announced_)
                ok = false;
            if (ok) {
                out->finish(at);
                out.reset();
                putInPlace(path);
            }
        } catch (const UsbError&) {
            out.reset();
            removeAll(path + ".part");
            throw;
        } catch (const Error& error) {
            logLine(std::string("USB: ") + error.what());
            ok = false;
        }
        out.reset();
        if (!ok) {
            removeAll(path + ".part");
            return StoreFull;
        }
        objects_[pendingHandle_].node = diskNode(pendingName_, path);
        objects_[updatesHandle_].children.push_back(pendingHandle_);
        traffic_.files++;
        if (received_)
            received_(path);
        return Ok;
    }

    NodePtr root_;
    std::string updates_;
    std::function<void(const std::string&)> received_;
    std::atomic<bool>& connected_;
    Traffic& traffic_;
    Buffer command_, response_, buffers_[2];
    std::vector<Object> objects_; ///< By handle. 0 is the top of the tree.
    u32 updatesHandle_ = 0;
    u64 session_ = 0;
    bool open_ = false, posted_ = false, fullPacket_ = false;
    std::vector<u32> results_;
    ReaderPtr reader_;
    u32 openHandle_ = 0;
    std::string pending_, pendingName_;
    u32 pendingHandle_ = 0;
    u64 announced_ = Unknown;
};

volatile int stopFlag;

} // namespace

void MtpServer::start(NodePtr root, const std::string& updates, std::function<void(const std::string&)> received)
{
    stop();
    stopFlag = 0;
#ifdef __SWITCH__
    tp_set_stop_flag(&stopFlag);
#endif
    if (!updates.empty())
        makeFolders(updates);
    if (const int result = tp_init(); result != TP_OK) {
        std::string why = "USB cannot be used";
#ifdef __SWITCH__
        why += std::string(" (") + tp_last_step() + ", " + resultText(tp_last_result()) + ")";
#endif
        throw Error(why);
    }
    thread_ = std::thread([this, root, updates, received] {
        try {
            Responder(root, updates, received, connected_, traffic).run();
        } catch (const std::exception& error) {
            logLine(std::string("USB: ") + error.what());
        }
        connected_ = false;
        tp_exit();
    });
}

void MtpServer::stop()
{
    if (!thread_.joinable())
        return;
    stopFlag = 1;
    thread_.join();
}

} // namespace yadt
