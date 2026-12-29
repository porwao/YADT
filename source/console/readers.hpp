// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/node.hpp"

#include <switch.h>

namespace yadt::console {

/// Throws an Error with the result and, if known, what it means.
void check(Result result, const std::string& what);

/// The raw bytes of an opened storage. Reads three times before it gives up. Closes it at the end.
class StorageReader : public Reader {
public:
    explicit StorageReader(FsStorage storage) : storage_(storage) {}
    ~StorageReader() override { fsStorageClose(&storage_); }
    StorageReader(const StorageReader&) = delete;
    StorageReader& operator=(const StorageReader&) = delete;
    void read(u64 offset, void* data, std::size_t size) override;
private:
    FsStorage storage_;
};

using OpenFileSystem = std::function<FsFileSystem()>;
/// Everything in a file system of the console, opened when somebody looks into it. Read-only.
NodePtr fileSystemNode(std::string name, OpenFileSystem open);

} // namespace yadt::console
