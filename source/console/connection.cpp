// SPDX-License-Identifier: GPL-3.0-or-later
#include "connection.hpp"

#include "../core/log.hpp"

#include <cstring>
#include <mutex>

namespace yadt::console {

constexpr u32 HungUp = 0xf601;

Connection::Connection()
{
    Result result = smGetServiceWrapper(&service_, smEncodeName("fsp-srv"));
    if (R_SUCCEEDED(result))
        result = serviceConvertToDomain(&service_); // Clones the session that kaiHEN lends out.
    if (R_FAILED(result))
        serviceClose(&service_);
    check(result, "Cannot reach the file system service");
}

std::shared_ptr<Connection> Connection::current()
{
    static std::mutex mutex;
    static std::shared_ptr<Connection> connection;
    const std::lock_guard<std::mutex> lock(mutex);
    u16 size = 0;
    if (!connection || R_FAILED(cmifQueryPointerBufferSize(connection->service_.session, &size))) {
        connection.reset();
        connection = std::make_shared<Connection>();
    }
    return connection;
}

Result Connection::open(u32 command, const void* in, u32 size, const char* path, Service* out, std::shared_ptr<void>* through)
{
    // Newer firmware may expect more input than libounce knows of. It takes no notice of zeros that
    // it does not need, so the second try sends some after the known input.
    u8 longer[0x100] = {};
    if (size > sizeof(longer) - 0x20)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (size)
        std::memcpy(longer, in, size);
    Result result = 0;
    for (const u32 length : { size, static_cast<u32>(alignUp(size, 8) + 0x10) }) {
        const auto connection = current();
        SfDispatchParams params = {};
        if (path) {
            params.buffer_attrs.attr0 = SfBufferAttr_HipcPointer | SfBufferAttr_In;
            params.buffers[0] = { path, FS_MAX_PATH };
        }
        params.out_num_objects = 1;
        params.out_objects = out;
        serviceAssumeDomain(&connection->service_);
        result = serviceDispatchImpl(&connection->service_, command, longer, length, nullptr, 0, params);
        if (R_SUCCEEDED(result)) {
            *through = connection;
            return result;
        }
        if ((result & 0x3fffff) != HungUp)
            return result;
        logLine("The file system service hung up on command " + std::to_string(command) + " with " + std::to_string(length) + " bytes");
    }
    return result;
}

OpenedData openDataTitle(u64 id, NcmStorageId place, const std::string& what)
{
    const struct {
        u8 place;
        u8 padding[7];
        u64 id;
    } in = { static_cast<u8>(place), {}, id };
    return openWith<OpenedData>(202, in, what);
}

OpenedFiles openProgram(u64 id, NcmStorageId place, u8 attributes, const std::string& what, Bytes* codeInfo)
{
    if (smGetServiceOverride(smEncodeName("fsp-ldr")) == INVALID_HANDLE)
        throw Error("The program files (exefs) need the loader's service, which this start of YADT did not get from kaiHEN");
    check(fsldrInitialize(), "Cannot open the loader's service");
    // The files live in this connection, so it has to stay open for as long as they are in use.
    std::shared_ptr<void> loader(nullptr, [](void*) { fsldrExit(); });
    FsCodeInfo info = {};
    FsFileSystem fs = {};
    check(fsldrOpenCodeFileSystem(&info, id, place, "", static_cast<FsContentAttributes>(attributes), &fs), what);
    if (codeInfo) {
        codeInfo->resize(sizeof(info));
        std::memcpy(codeInfo->data(), &info, sizeof(info));
    }
    return OpenedFiles(fs, std::move(loader));
}

} // namespace yadt::console
