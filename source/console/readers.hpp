// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/node.hpp"
#include "connection.hpp"

namespace yadt::console {

/// The raw bytes of an opened storage. Reads three times before it gives up. Closes it at the end.
class StorageReader : public Reader {
public:
    explicit StorageReader(OpenedData data) : data_(std::move(data)) {}
    void read(u64 offset, void* data, std::size_t size) override;
private:
    OpenedData data_;
};

/// The raw bytes of a storage as a file. Opens it once at the start, so that a problem shows now.
NodePtr dataNode(const std::string& name, const std::function<OpenedData()>& open);

/// Everything in a folder of a file system of the console, opened when somebody looks into it. Read-only.
NodePtr fileSystemNode(std::string name, std::function<OpenedFiles()> open, std::string folder = "");

} // namespace yadt::console
