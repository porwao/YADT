// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/common.hpp"

#include <memory>
#include <string>
#include <switch.h>

namespace yadt::console {

/// Throws an Error with the result and, if known, what it means.
void check(Result result, const std::string& what);

/// Something that the file system service opened for YADT, such as FsFileSystem. Closes it at the end,
/// and before the connection that it lives in.
template <typename T, void (*Close)(T*)>
class Opened {
public:
    using Raw = T;
    Opened(T it, std::shared_ptr<void> through = nullptr) : it_(it), through_(std::move(through)) {}
    Opened(Opened&& other) noexcept : it_(other.it_), through_(std::move(other.through_)) { other.it_ = {}; }
    ~Opened()
    {
        if (serviceIsActive(&it_.s))
            Close(&it_);
    }
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;
    T* get() { return &it_; }
private:
    T it_;
    std::shared_ptr<void> through_;
};
using OpenedFiles = Opened<FsFileSystem, fsFsClose>;
using OpenedData = Opened<FsStorage, fsStorageClose>;
using OpenedSaveList = Opened<FsSaveDataInfoReader, fsSaveDataInfoReaderClose>;
using OpenedDevice = Opened<FsDeviceOperator, fsDeviceOperatorClose>;

/// A connection to the file system service that is only for dumping.
///
/// The service hangs up (2001-0123) when it cannot make sense of a request. libounce's connection
/// has the SD card on it, so nothing would work any more. Here, only what was opened through the
/// connection is lost, and the next request gets a new one.
class Connection {
public:
    Connection();
    ~Connection() { serviceClose(&service_); }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    /// One of the service's commands that open something. `path` is a text of FS_MAX_PATH bytes, or null.
    static Result open(u32 command, const void* in, u32 size, const char* path, Service* out, std::shared_ptr<void>* through);

private:
    static std::shared_ptr<Connection> current();
    Service service_ = {};
};

/// Opens something with a command of the file system service that takes `in`.
template <typename T, typename In>
T openWith(u32 command, const In& in, const std::string& what, const char* path = nullptr)
{
    typename T::Raw raw = {};
    std::shared_ptr<void> through;
    check(Connection::open(command, &in, sizeof(in), path, &raw.s, &through), what);
    return T(raw, std::move(through));
}

/// The same for a command that takes nothing.
template <typename T>
T openWith(u32 command, const std::string& what)
{
    typename T::Raw raw = {};
    std::shared_ptr<void> through;
    check(Connection::open(command, nullptr, 0, nullptr, &raw.s, &through), what);
    return T(raw, std::move(through));
}

/// The data of an add-on or of a data title of the system.
OpenedData openDataTitle(u64 id, NcmStorageId place, const std::string& what);

/// The program files of a title. The system decrypts them for its own loader, whose service kaiHEN lends out.
/// `codeInfo` gets what the loader checks the code's signature with.
OpenedFiles openProgram(u64 id, NcmStorageId place, u8 attributes, const std::string& what, Bytes* codeInfo = nullptr);

} // namespace yadt::console
